#include "slideshowstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace GxdeWallpaper {

static const char *kVersionKey = "version";
static const char *kSourceKey = "source";
static const char *kOrderKey = "order";
static const char *kLockFollowKey = "lockFollow";
static const char *kCategoryPrefix = "category:";
static const char *kDirPrefix = "dir:";

SlideshowStore::SlideshowStore(QObject *parent)
    : QObject(parent)
    , m_source(defaultSource())
    , m_order(defaultOrder())
    , m_lockFollow(false)
{
    load();
}

QString SlideshowStore::configFilePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/GXDE/gxde-wallpaper-chooser/slideshow.json");
}

QString SlideshowStore::defaultSource()
{
    return QStringLiteral("all");
}

QString SlideshowStore::defaultOrder()
{
    return QStringLiteral("random");
}

bool SlideshowStore::isValidSource(const QString &source)
{
    if (source == QLatin1String("all")
            || source == QLatin1String("system")
            || source == QLatin1String("custom"))
        return true;

    if (source.startsWith(QLatin1String(kCategoryPrefix))) {
        const QString name = source.mid(QLatin1String(kCategoryPrefix).size());
        return !name.trimmed().isEmpty();
    }

    if (source.startsWith(QLatin1String(kDirPrefix))) {
        const QString path = source.mid(QLatin1String(kDirPrefix).size());
        return !path.isEmpty() && QDir::isAbsolutePath(path);
    }

    return false;
}

bool SlideshowStore::isValidOrder(const QString &order)
{
    return order == QLatin1String("random")
        || order == QLatin1String("sequential")
        || order == QLatin1String("reverse");
}

QString SlideshowStore::source() const
{
    return m_source;
}

QString SlideshowStore::order() const
{
    return m_order;
}

bool SlideshowStore::lockFollow() const
{
    return m_lockFollow;
}

void SlideshowStore::load()
{
    m_source = defaultSource();
    m_order = defaultOrder();
    m_lockFollow = false;

    QFile file(configFilePath());
    if (!file.open(QIODevice::ReadOnly))
        return;

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return;

    const QJsonObject root = doc.object();
    // 与插件 normalize_settings 对齐：声明了不支持的 version 时整体回退默认
    if (root.contains(QLatin1String(kVersionKey))) {
        const QJsonValue version = root.value(QLatin1String(kVersionKey));
        if (!version.isDouble() || version.toDouble() != 1.0)
            return;
    }

    const QString source = root.value(QLatin1String(kSourceKey)).toString();
    if (isValidSource(source))
        m_source = source;
    const QString order = root.value(QLatin1String(kOrderKey)).toString();
    if (isValidOrder(order))
        m_order = order;
    const QJsonValue lockFollow = root.value(QLatin1String(kLockFollowKey));
    if (lockFollow.isBool())
        m_lockFollow = lockFollow.toBool();
}

bool SlideshowStore::save(bool lockFollowAuthoritative)
{
    const QString filePath = configFilePath();
    if (!QDir().mkpath(QFileInfo(filePath).absolutePath()))
        return false;

    // 保留未知字段与磁盘上其它写入方的字段；source/order 以本窗口为准，
    // lockFollow 仅在显式切换开关时以内存为准。
    QJsonObject root;
    QFile existing(filePath);
    if (existing.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(existing.readAll());
        if (doc.isObject()) {
            const QJsonObject disk = doc.object();
            const QJsonValue version = disk.value(QLatin1String(kVersionKey));
            if (!version.isUndefined()) {
                if (version.isDouble() && version.toDouble() == 1.0)
                    root = disk;
            } else {
                root = disk;
            }
        }
    }

    if (!lockFollowAuthoritative) {
        const QJsonValue diskLockFollow =
            root.value(QLatin1String(kLockFollowKey));
        m_lockFollow = diskLockFollow.isBool() && diskLockFollow.toBool();
    }

    root.insert(QLatin1String(kVersionKey), 1);
    root.insert(QLatin1String(kSourceKey), m_source);
    root.insert(QLatin1String(kOrderKey), m_order);
    root.insert(QLatin1String(kLockFollowKey), m_lockFollow);

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
}

bool SlideshowStore::setSource(const QString &source)
{
    if (!isValidSource(source))
        return false;
    if (m_source == source)
        return true;

    const QString previous = m_source;
    m_source = source;
    if (!save(false)) {
        m_source = previous;
        return false;
    }
    emit changed();
    return true;
}

bool SlideshowStore::setOrder(const QString &order)
{
    if (!isValidOrder(order))
        return false;
    if (m_order == order)
        return true;

    const QString previous = m_order;
    m_order = order;
    if (!save(false)) {
        m_order = previous;
        return false;
    }
    emit changed();
    return true;
}

bool SlideshowStore::setLockFollow(bool enabled)
{
    if (m_lockFollow == enabled)
        return true;

    const bool previous = m_lockFollow;
    m_lockFollow = enabled;
    if (!save(true)) {
        m_lockFollow = previous;
        return false;
    }
    emit changed();
    return true;
}

void SlideshowStore::reload()
{
    const QString previousSource = m_source;
    const QString previousOrder = m_order;
    const bool previousLockFollow = m_lockFollow;
    load();
    if (m_source != previousSource || m_order != previousOrder
            || m_lockFollow != previousLockFollow)
        emit changed();
}

} // namespace GxdeWallpaper
