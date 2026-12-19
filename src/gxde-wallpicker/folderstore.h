/*
 * 用户通过「浏览」添加的壁纸来源文件夹。
 *
 * 与「自定义分类」不同：这里的每一项是一个真实的文件系统目录，
 * 扫描时递归收录其所有子目录中的图片/动态壁纸，统一归入 dir:<根目录> 来源；
 * 只保存目录信息，不复制/移动/删除磁盘上的壁纸文件。
 * 系统壁纸根目录、自定义壁纸库及其祖先/子目录属于保留目录，不会被保存或加载
 * （见 isReservedWallpaperDir()），避免劫持 system/custom 来源；加载时若发现
 * folders.json 含保留目录/非规范化/重复项，会原子写回仅保留有效普通目录的列表
 * （保持顺序，不删除磁盘文件）。
 * 持久化在 ~/.config/GXDE/gxde-wallpaper-chooser/folders.json：
 *
 *   {
 *     "version": 1,
 *     "folders": [
 *       "/home/user/Pictures/wallpapers"
 *     ]
 *   }
 */
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

namespace GxdeWallpaper {

class FolderStore : public QObject
{
    Q_OBJECT
public:
    explicit FolderStore(QObject *parent = nullptr);

    QStringList folders() const;
    bool contains(const QString &path) const;

    // 添加/移除来源目录；失败时返回 false（路径无效、目录不存在、保留目录、写盘失败等）
    bool add(const QString &path);
    bool remove(const QString &path);

    // 重新从磁盘读取 folders.json（重载时外部修改可即时生效）
    void reload();

    // 配置文件路径（便于测试/展示）
    static QString configFilePath();

    // 规范化路径：转本地路径、解析符号链接；不可用时返回空串
    static QString normalizedPath(const QString &pathOrUrl);

signals:
    void changed();

private:
    void load();
    bool save() const;

    QStringList m_folders;
};

} // namespace GxdeWallpaper
