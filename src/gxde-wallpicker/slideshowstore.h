/*
 * 桌面壁纸轮播的「来源」与「播放顺序」配置。
 *
 * 高级轮播调度由 gxde-daemon 的 wallpaper-slideshow 插件完成；
 * 本程序负责在壁纸页提供配置并写入 ~/.config/GXDE/gxde-wallpaper-chooser/slideshow.json：
 *
 *   {
 *     "version": 1,
 *     "source": "all",          // all | system | custom | category:<name> | dir:<abs-path>
 *     "order": "random",        // random | sequential | reverse
 *     "lockFollow": false       // true = 锁屏跟随桌面背景（图片/视频），false = 保持手动锁屏
 *   }
 *
 * 默认 source=all、order=random、lockFollow=false；读取到非法值/缺失字段时回退默认。
 * 间隔策略（关闭/秒数/login/wakeup）仍由 gsettings
 * com.deepin.dde.appearance wallpaper-slideshow 保存，由插件监听。
 */
#pragma once

#include <QObject>
#include <QString>

namespace GxdeWallpaper {

class SlideshowStore : public QObject
{
    Q_OBJECT
public:
    explicit SlideshowStore(QObject *parent = nullptr);

    QString source() const;
    QString order() const;
    bool lockFollow() const;

    // 设置来源/播放顺序；非法值返回 false 且不改动当前配置
    bool setSource(const QString &source);
    bool setOrder(const QString &order);
    // 设置锁屏是否跟随桌面背景；立即持久化
    bool setLockFollow(bool enabled);

    // 重新从磁盘读取 slideshow.json
    void reload();

    // 配置文件路径（便于测试/展示）
    static QString configFilePath();

    // 合法取值判断（供 UI/校验复用）
    static bool isValidSource(const QString &source);
    static bool isValidOrder(const QString &order);

    static QString defaultSource();
    static QString defaultOrder();

signals:
    void changed();

private:
    void load();
    // lockFollowAuthoritative=false 时保留磁盘上其它写入方（插件）更新的
    // lockFollow，避免旧窗口用内存值覆盖插件的「手动锁屏 → 关闭跟随」。
    bool save(bool lockFollowAuthoritative = true);

    QString m_source;
    QString m_order;
    bool m_lockFollow = false;
};

} // namespace GxdeWallpaper
