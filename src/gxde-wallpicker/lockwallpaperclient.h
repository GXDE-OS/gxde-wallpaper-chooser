/*
 * GXDE 锁屏壁纸（优先 top.gxde.Lock，回退 top.gxde.DisplayManager）。
 *
 * 桌面壁纸走 com.deepin.daemon.Appearance / gsettings；锁屏壁纸必须单独设置：
 *   - gxde-lock 2.x 在会话总线提供 top.gxde.Lock：
 *       * SetLockWallpaperOverride(path) 接受图片和视频：图片保存到
 *         ~/.local/share/gxde-lock/lock-wallpaper-override 静态副本并转发给
 *         gxdm，让登录界面也使用同一张图；视频只记录当前会话锁屏媒体并由
 *         锁屏按原路径引用，不写入图片 override（gxdm 不改、也不播放视频）；
 *         LockWallpaperOverride() 返回当前会话锁屏媒体路径；
 *       * ClearLockWallpaperOverride() 删除会话媒体/副本并通知 gxdm 恢复默认。
 *   - 旧系统只有 gxdm 的 top.gxde.DisplayManager（只写登录界面覆盖文件，
 *     旧锁屏可能读取它；仅支持静态图片）。因此优先 top.gxde.Lock，仅在服务
 *     不可用或 D-Bus 调用失败时回退 top.gxde.DisplayManager；视频不会回退到
 *     gxdm，避免把视频当作图片写入静态 override。
 *
 * 另用 ~/.config/GXDE/gxde-wallpaper-chooser/lock-wallpaper-source.json 记录
 * 原始文件路径，供重新打开窗口时把 gxde-lock/gxdm 的 override 副本路径映射
 * 回原条目，保证高亮与「取消」恢复都使用用户选择的原图。
 *
 * 所有调用异步；服务不可用或调用失败经信号通知调用方。
 */
#pragma once

#include <QObject>
#include <QString>

class QDBusInterface;

namespace GxdeWallpaper {

class LockWallpaperClient : public QObject
{
    Q_OBJECT
public:
    explicit LockWallpaperClient(QObject *parent = nullptr);

    bool available() const;

    // 最近一次已知的锁屏壁纸路径（空 = 无覆盖/未知）
    QString lastKnownCurrent() const { return m_lastKnown; }

    void fetchCurrent();
    void applyLockWallpaper(const QString &path);
    void clearLockWallpaper();

signals:
    void currentReady(const QString &path);
    void applied(const QString &path);
    void applyFailed(const QString &path, const QString &reason);

private:
    void fetchCurrentFrom(int startIndex);
    void applyLockWallpaperFrom(int startIndex, const QString &requestedPath,
                                const QString &persistedPath, bool isVideo);
    void clearLockWallpaperFrom(int startIndex);

    QString m_lastKnown;
};

} // namespace GxdeWallpaper
