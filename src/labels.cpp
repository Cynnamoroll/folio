#include "labels.h"
#include "pathwatch.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QPointer>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <utility>

QString Labels::s_storageFile;

namespace {
QPointer<Labels> &singleton() {
    static QPointer<Labels> instance;
    return instance;
}
} // namespace

Labels::Labels(QObject *parent) : QObject(parent) {
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &Labels::reload);
}

Labels *Labels::instance() {
    auto &inst = singleton();
    if (!inst)
        inst = new Labels(QCoreApplication::instance());
    return inst;
}

const QStringList &Labels::validIds() {
    static const QStringList ids{
        QStringLiteral("red"),
        QStringLiteral("orange"),
        QStringLiteral("yellow"),
        QStringLiteral("green"),
        QStringLiteral("blue"),
        QStringLiteral("purple"),
        QStringLiteral("gray"),
    };
    return ids;
}

bool Labels::isValid(const QString &label) {
    return validIds().contains(label);
}

QString Labels::nameFor(const QString &label) {
    if (label == QLatin1String("red")) return tr("Red");
    if (label == QLatin1String("orange")) return tr("Orange");
    if (label == QLatin1String("yellow")) return tr("Yellow");
    if (label == QLatin1String("green")) return tr("Green");
    if (label == QLatin1String("blue")) return tr("Blue");
    if (label == QLatin1String("purple")) return tr("Purple");
    if (label == QLatin1String("gray")) return tr("Gray");
    return {};
}

QVariantList Labels::availableLabels() {
    QVariantList list;
    const QStringList &ids = validIds();
    list.reserve(ids.size());
    for (const QString &id : ids)
        list << QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), nameFor(id)}};
    return list;
}

void Labels::setStorageFile(const QString &file) {
    s_storageFile = file;
    if (auto *inst = singleton().data())
        inst->loadFrom(storageFile(), true);
}

QString Labels::storageFile() {
    if (!s_storageFile.isEmpty())
        return s_storageFile;
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/folio/labels.json");
}

QString Labels::normalizePath(const QString &path) {
    if (!path.startsWith(QLatin1Char('/')))
        return {};
    return QDir::cleanPath(path);
}

QHash<QString, QString> Labels::readFile(const QString &filePath, bool *existed, bool *ok) {
    if (existed)
        *existed = false;
    if (ok)
        *ok = true;
    QFile file(filePath);
    if (!file.exists())
        return {};
    if (existed)
        *existed = true;
    if (!file.open(QIODevice::ReadOnly)) {
        if (ok)
            *ok = false;
        return {};
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (ok)
            *ok = false;
        return {};
    }
    const QJsonObject obj = doc.object();
    QHash<QString, QString> result;
    result.reserve(obj.size());
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        const QString path = normalizePath(it.key());
        const QString label = it.value().toString();
        if (!path.isEmpty() && isValid(label))
            result.insert(path, label);
    }
    return result;
}

bool Labels::writeFile(const QString &filePath, const QHash<QString, QString> &labels) {
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QJsonObject obj;
    for (auto it = labels.cbegin(); it != labels.cend(); ++it)
        obj.insert(it.key(), it.value());
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    return file.commit();
}

QStringList Labels::diffPaths(const QHash<QString, QString> &before, const QHash<QString, QString> &after) {
    QSet<QString> changed;
    for (auto it = before.cbegin(); it != before.cend(); ++it)
        if (after.value(it.key()) != it.value())
            changed.insert(it.key());
    for (auto it = after.cbegin(); it != after.cend(); ++it)
        if (before.value(it.key()) != it.value())
            changed.insert(it.key());
    return QStringList(changed.cbegin(), changed.cend());
}

void Labels::watchStorage(const QString &filePath) {
    if (filePath.isEmpty())
        return;
    armPathWatch(m_watcher, {filePath}, false);
}

void Labels::loadFrom(const QString &filePath, bool notify) {
    m_debounce.stop();
    const bool switched = m_loaded && m_loadedPath != filePath;
    bool ok = false;
    QHash<QString, QString> loaded = readFile(filePath, nullptr, &ok);
    m_loadedPath = filePath;
    m_loaded = true;
    watchStorage(filePath);
    if (!ok && !switched)
        return;
    const QHash<QString, QString> previous = std::move(m_labels);
    m_labels = std::move(loaded);
    if (!notify)
        return;
    if (switched) {
        if (!previous.isEmpty() || !m_labels.isEmpty())
            emit changed({});
        return;
    }
    const QStringList diff = diffPaths(previous, m_labels);
    if (!diff.isEmpty())
        emit changed(diff);
}

void Labels::ensureLoaded() {
    const QString wanted = storageFile();
    if (m_loaded && m_loadedPath == wanted)
        return;
    loadFrom(wanted, false);
}

void Labels::reload() {
    loadFrom(storageFile(), true);
}

QString Labels::labelFor(const QString &path) {
    ensureLoaded();
    const QString clean = normalizePath(path);
    return clean.isEmpty() ? QString() : m_labels.value(clean);
}

QString Labels::commonLabel(const QStringList &paths) {
    ensureLoaded();
    QString common;
    bool any = false;
    for (const QString &raw : paths) {
        const QString clean = normalizePath(raw);
        if (clean.isEmpty())
            return {};
        const QString label = m_labels.value(clean);
        if (label.isEmpty())
            return {};
        if (!any) {
            common = label;
            any = true;
        } else if (label != common) {
            return {};
        }
    }
    return common;
}

bool Labels::hasAnyLabel(const QStringList &paths) {
    ensureLoaded();
    for (const QString &raw : paths) {
        const QString clean = normalizePath(raw);
        if (!clean.isEmpty() && m_labels.contains(clean))
            return true;
    }
    return false;
}

bool Labels::setLabel(const QStringList &paths, const QString &label) {
    if (!label.isEmpty() && !isValid(label))
        return false;
    ensureLoaded();
    QStringList cleanPaths;
    cleanPaths.reserve(paths.size());
    for (const QString &raw : paths) {
        const QString clean = normalizePath(raw);
        if (!clean.isEmpty() && !cleanPaths.contains(clean))
            cleanPaths << clean;
    }
    if (cleanPaths.isEmpty())
        return true;

    const QString filePath = storageFile();
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QLockFile lock(filePath + QStringLiteral(".lock"));
    lock.setStaleLockTime(5000);
    if (!lock.lock())
        return false;

    bool existed = false;
    bool ok = false;
    QHash<QString, QString> disk = readFile(filePath, &existed, &ok);
    if (!ok)
        return false;
    QHash<QString, QString> merged = disk;
    for (const QString &p : std::as_const(cleanPaths)) {
        if (label.isEmpty())
            merged.remove(p);
        else
            merged.insert(p, label);
    }

    if (merged != disk || (!existed && !merged.isEmpty())) {
        if (!writeFile(filePath, merged))
            return false;
    }

    const QHash<QString, QString> previous = std::move(m_labels);
    m_labels = std::move(merged);
    m_loadedPath = filePath;
    m_loaded = true;
    watchStorage(filePath);

    const QStringList affected = diffPaths(previous, m_labels);
    if (!affected.isEmpty())
        emit changed(affected);
    return true;
}

void Labels::renamed(const QString &from, const QString &to) {
    renamed(QList<QPair<QString, QString>>{{from, to}});
}

void Labels::renamed(const QList<QPair<QString, QString>> &moves) {
    struct Move {
        QString before;
        QString after;
        QString beforePrefix;
        QString afterPrefix;
    };
    QList<Move> normalized;
    normalized.reserve(moves.size());
    for (const auto &[from, to] : moves) {
        const QString before = normalizePath(from);
        const QString after = normalizePath(to);
        if (before.isEmpty() || after.isEmpty() || before == after)
            continue;
        normalized.append({
            before,
            after,
            before.endsWith(QLatin1Char('/')) ? before : before + QLatin1Char('/'),
            after.endsWith(QLatin1Char('/')) ? after : after + QLatin1Char('/'),
        });
    }
    if (normalized.isEmpty())
        return;
    ensureLoaded();

    bool touched = false;
    for (auto it = m_labels.cbegin(); it != m_labels.cend() && !touched; ++it) {
        const QString &k = it.key();
        for (const Move &m : std::as_const(normalized)) {
            if (k == m.before || k.startsWith(m.beforePrefix) || k == m.after || k.startsWith(m.afterPrefix)) {
                touched = true;
                break;
            }
        }
    }
    if (!touched)
        return;

    const QString filePath = storageFile();
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QLockFile lock(filePath + QStringLiteral(".lock"));
    lock.setStaleLockTime(5000);
    if (!lock.lock())
        return;

    bool ok = false;
    const QHash<QString, QString> disk = readFile(filePath, nullptr, &ok);
    if (!ok)
        return;

    QHash<QString, QString> updated = disk;
    for (const Move &m : std::as_const(normalized)) {
        if (updated.isEmpty())
            break;
        QHash<QString, QString> next;
        next.reserve(updated.size());
        for (auto it = updated.cbegin(); it != updated.cend(); ++it) {
            const QString &k = it.key();
            if (k == m.before)
                next.insert(m.after, it.value());
            else if (k.startsWith(m.beforePrefix))
                next.insert(m.afterPrefix + k.mid(m.beforePrefix.size()), it.value());
            else if (k == m.after || k.startsWith(m.afterPrefix))
                continue;
            else
                next.insert(k, it.value());
        }
        updated = std::move(next);
    }

    if (updated != disk) {
        if (!writeFile(filePath, updated))
            return;
    }

    const QHash<QString, QString> previous = std::move(m_labels);
    m_labels = std::move(updated);
    m_loadedPath = filePath;
    m_loaded = true;
    watchStorage(filePath);

    const QStringList affected = diffPaths(previous, m_labels);
    if (!affected.isEmpty())
        emit changed(affected);
}

void Labels::removed(const QStringList &paths) {
    if (paths.isEmpty())
        return;
    ensureLoaded();
    if (m_labels.isEmpty())
        return;

    QStringList targets;
    QStringList prefixes;
    for (const QString &raw : paths) {
        const QString clean = normalizePath(raw);
        if (clean.isEmpty())
            continue;
        targets << clean;
        prefixes << (clean.endsWith(QLatin1Char('/')) ? clean : clean + QLatin1Char('/'));
    }
    if (targets.isEmpty())
        return;

    auto matches = [&](const QString &key) {
        for (qsizetype i = 0; i < targets.size(); ++i)
            if (key == targets.at(i) || key.startsWith(prefixes.at(i)))
                return true;
        return false;
    };

    bool any = false;
    for (auto it = m_labels.cbegin(); it != m_labels.cend(); ++it) {
        if (matches(it.key())) {
            any = true;
            break;
        }
    }
    if (!any)
        return;

    const QString filePath = storageFile();
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QLockFile lock(filePath + QStringLiteral(".lock"));
    lock.setStaleLockTime(5000);
    if (!lock.lock())
        return;

    bool ok = false;
    const QHash<QString, QString> disk = readFile(filePath, nullptr, &ok);
    if (!ok)
        return;
    QHash<QString, QString> updated;
    updated.reserve(disk.size());
    for (auto it = disk.cbegin(); it != disk.cend(); ++it)
        if (!matches(it.key()))
            updated.insert(it.key(), it.value());

    if (updated != disk) {
        if (!writeFile(filePath, updated))
            return;
    }

    const QHash<QString, QString> previous = std::move(m_labels);
    m_labels = std::move(updated);
    m_loadedPath = filePath;
    m_loaded = true;
    watchStorage(filePath);

    const QStringList affected = diffPaths(previous, m_labels);
    if (!affected.isEmpty())
        emit changed(affected);
}
