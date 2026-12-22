#include "lockwallpaperclient.h"

#include "wallpaperentry.h"

#include <QCryptographicHash>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

namespace GxdeWallpaper {

namespace {

struct Endpoint {
    const char *service;
    const char *path;
    const char *iface;
};

// 首选 gxde-lock 2.x 的 top.gxde.Lock（同时保存用户锁屏封面并转发 gxdm）；
// 旧系统只有 gxdm 的 top.gxde.DisplayManager，作为回退。
static const Endpoint kEndpoints[] = {
    {"top.gxde.Lock", "/top/gxde/Lock", "top.gxde.Lock"},
    {"top.gxde.DisplayManager", "/top/gxde/DisplayManager",
     "top.gxde.DisplayManager"},
};
static const int kEndpointCount = int(sizeof(kEndpoints) / sizeof(kEndpoints[0]));
static const int kTimeoutMs = 3000;

bool endpointRegistered(int index)
{
    auto *iface = QDBusConnection::sessionBus().interface();
    return iface
        && iface->isServiceRegistered(QLatin1String(kEndpoints[index].service)).value();
}

int nextRegisteredEndpoint(int startIndex)
{
    for (int i = qMax(0, startIndex); i < kEndpointCount; ++i) {
        if (endpointRegistered(i))
            return i;
    }
    return -1;
}

bool anyEndpointRegistered()
{
    return nextRegisteredEndpoint(0) >= 0;
}

QString lockSourceMarkerPath()
{
    // 原始锁屏壁纸路径（供窗口重开后把 gxde-lock/gxdm 的 override 副本映射回
    // 原条目、保证高亮与「取消」恢复使用用户选择的原图）。
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/GXDE/gxde-wallpaper-chooser/lock-wallpaper-source.json");
}

QByteArray fileMd5(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QByteArray();
    QCryptographicHash hash(QCryptographicHash::Md5);
    if (!hash.addData(&file))
        return QByteArray();
    return hash.result();
}

bool filesHaveSameContent(const QString &a, const QString &b)
{
    const QFileInfo ia(a);
    const QFileInfo ib(b);
    if (!ia.isFile() || !ib.isFile() || ia.size() != ib.size())
        return false;
    const QByteArray ha = fileMd5(a);
    const QByteArray hb = fileMd5(b);
    return !ha.isEmpty() && ha == hb;
}

QString resolveOriginalLockSource(const QString &storedPath)
{
    const QString markerPath = lockSourceMarkerPath();
    QFile file(markerPath);
    if (!file.open(QIODevice::ReadOnly))
        return storedPath;

    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    const QString original = root.value(QStringLiteral("original")).toString();
    if (original.isEmpty())
        return storedPath;

    const QFileInfo originalInfo(original);
    const QFileInfo storedInfo(storedPath);
    if (originalInfo.isFile()
            && originalInfo.canonicalFilePath() == storedInfo.canonicalFilePath())
        return original;
    if (filesHaveSameContent(original, storedPath))
        return original;

    // 副本与记录的原始文件已不一致（用户通过其它方式改了锁屏），清掉过期记录。
    QFile::remove(markerPath);
    return storedPath;
}

void writeLockSourceMarker(const QString &originalPath)
{
    const QString markerPath = lockSourceMarkerPath();
    if (!QDir().mkpath(QFileInfo(markerPath).absolutePath())) {
        qWarning() << "lock wallpaper marker: cannot create directory for"
                   << markerPath;
        return;
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("original"), originalPath);
    root.insert(QStringLiteral("updated"), QDateTime::currentMSecsSinceEpoch());

    QSaveFile file(markerPath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "lock wallpaper marker: cannot open" << markerPath;
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit())
        qWarning() << "lock wallpaper marker: failed to commit" << markerPath;
}

void removeLockSourceMarker()
{
    QFile::remove(lockSourceMarkerPath());
}

} // namespace

LockWallpaperClient::LockWallpaperClient(QObject *parent)
    : QObject(parent)
{
}

bool LockWallpaperClient::available() const
{
    return anyEndpointRegistered();
}

void LockWallpaperClient::fetchCurrent()
{
    fetchCurrentFrom(0);
}

void LockWallpaperClient::fetchCurrentFrom(int startIndex)
{
    const int index = nextRegisteredEndpoint(startIndex);
    if (index < 0) {
        m_lastKnown.clear();
        emit currentReady(QString());
        return;
    }

    const Endpoint ep = kEndpoints[index];
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QLatin1String(ep.service), QLatin1String(ep.path),
        QLatin1String(ep.iface), QStringLiteral("LockWallpaperOverride"));

    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(msg, kTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, index](QDBusPendingCallWatcher *w) {
                w->deleteLater();

                if (w->error().isValid()) {
                    if (nextRegisteredEndpoint(index + 1) >= 0) {
                        fetchCurrentFrom(index + 1);
                        return;
                    }
                    qWarning() << "query lock wallpaper failed:"
                               << w->error().message();
                    m_lastKnown.clear();
                    emit currentReady(QString());
                    return;
                }

                const QDBusReply<QString> reply(w->reply());
                if (!reply.isValid()) {
                    if (nextRegisteredEndpoint(index + 1) >= 0) {
                        fetchCurrentFrom(index + 1);
                        return;
                    }
                    m_lastKnown.clear();
                    emit currentReady(QString());
                    return;
                }

                QString path = reply.value();
                if (path.isEmpty()) {
                    removeLockSourceMarker();
                } else {
                    path = resolveOriginalLockSource(path);
                }
                m_lastKnown = path;
                emit currentReady(path);
            });
}

void LockWallpaperClient::applyLockWallpaper(const QString &path)
{
    const QString localPath = GxdeWallpaper::localPathOf(path);
    if (localPath.isEmpty()
            || !GxdeWallpaper::isSupportedWallpaperFile(localPath)) {
        emit applyFailed(path, tr("Lock screen wallpaper must be an image or a video"));
        return;
    }
    const bool isVideo = GxdeWallpaper::isVideoFile(localPath);

    if (!available()) {
        emit applyFailed(path, tr("Lock screen wallpaper service unavailable (top.gxde.Lock / top.gxde.DisplayManager)"));
        return;
    }

    // 使用 canonical 路径：chooser 不复制文件；图片由 gxde-lock 保存静态副本
    // 供 gxdm，视频由锁屏按原路径引用，卡片高亮仍能匹配原条目。
    const QFileInfo info(localPath);
    const QString persisted = info.canonicalFilePath().isEmpty()
        ? info.absoluteFilePath() : info.canonicalFilePath();
    if (persisted.isEmpty()) {
        emit applyFailed(path, tr("Failed to save lock screen wallpaper"));
        return;
    }

    applyLockWallpaperFrom(0, path, persisted, isVideo);
}

void LockWallpaperClient::applyLockWallpaperFrom(int startIndex,
                                                 const QString &requestedPath,
                                                 const QString &persistedPath,
                                                 bool isVideo)
{
    int index = nextRegisteredEndpoint(startIndex);
    // gxdm（top.gxde.DisplayManager）只处理静态图片，且不能把视频写入图片
    // override；视频只能由 gxde-lock 的 top.gxde.Lock 设置。
    if (isVideo && index > 0)
        index = -1;
    if (index < 0) {
        if (isVideo) {
            emit applyFailed(requestedPath, tr("Lock screen video wallpapers are only supported by gxde-lock (top.gxde.Lock)"));
        } else {
            emit applyFailed(requestedPath, tr("Lock screen wallpaper service unavailable (top.gxde.Lock / top.gxde.DisplayManager)"));
        }
        return;
    }

    const Endpoint ep = kEndpoints[index];
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QLatin1String(ep.service), QLatin1String(ep.path),
        QLatin1String(ep.iface), QStringLiteral("SetLockWallpaperOverride"));
    msg << persistedPath;

    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(msg, kTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, index, requestedPath, persistedPath, isVideo](QDBusPendingCallWatcher *w) {
                w->deleteLater();

                if (w->error().isValid()) {
                    if (!isVideo && nextRegisteredEndpoint(index + 1) >= 0) {
                        applyLockWallpaperFrom(index + 1, requestedPath,
                                               persistedPath, isVideo);
                        return;
                    }
                    qWarning() << "set lock wallpaper failed:"
                               << w->error().message();
                    emit applyFailed(requestedPath, w->error().message());
                    return;
                }

                const QDBusReply<bool> reply(w->reply());
                if (!reply.isValid()) {
                    if (!isVideo && nextRegisteredEndpoint(index + 1) >= 0) {
                        applyLockWallpaperFrom(index + 1, requestedPath,
                                               persistedPath, isVideo);
                        return;
                    }
                    emit applyFailed(requestedPath,
                                     tr("Lock screen wallpaper service returned invalid result"));
                    return;
                }
                if (!reply.value()) {
                    emit applyFailed(requestedPath,
                                     tr("Lock screen wallpaper service refused the setting"));
                    return;
                }

                writeLockSourceMarker(persistedPath);
                m_lastKnown = persistedPath;
                emit applied(persistedPath);
            });
}

void LockWallpaperClient::clearLockWallpaper()
{
    if (!available()) {
        emit applyFailed(QString(), tr("Lock screen wallpaper service unavailable (top.gxde.Lock / top.gxde.DisplayManager)"));
        return;
    }
    clearLockWallpaperFrom(0);
}

void LockWallpaperClient::clearLockWallpaperFrom(int startIndex)
{
    const int index = nextRegisteredEndpoint(startIndex);
    if (index < 0) {
        emit applyFailed(QString(), tr("Lock screen wallpaper service unavailable (top.gxde.Lock / top.gxde.DisplayManager)"));
        return;
    }

    const Endpoint ep = kEndpoints[index];
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QLatin1String(ep.service), QLatin1String(ep.path),
        QLatin1String(ep.iface), QStringLiteral("ClearLockWallpaperOverride"));

    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(msg, kTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, index](QDBusPendingCallWatcher *w) {
                w->deleteLater();

                if (w->error().isValid()) {
                    if (nextRegisteredEndpoint(index + 1) >= 0) {
                        clearLockWallpaperFrom(index + 1);
                        return;
                    }
                    emit applyFailed(QString(), w->error().message());
                    return;
                }

                const QDBusReply<bool> reply(w->reply());
                if (!reply.isValid()) {
                    if (nextRegisteredEndpoint(index + 1) >= 0) {
                        clearLockWallpaperFrom(index + 1);
                        return;
                    }
                    emit applyFailed(QString(),
                                     tr("Lock screen wallpaper service returned invalid result"));
                    return;
                }
                if (!reply.value()) {
                    emit applyFailed(QString(),
                                     tr("Lock screen wallpaper service refused the setting"));
                    return;
                }

                removeLockSourceMarker();
                m_lastKnown.clear();
                emit currentReady(QString());
            });
}

} // namespace GxdeWallpaper
