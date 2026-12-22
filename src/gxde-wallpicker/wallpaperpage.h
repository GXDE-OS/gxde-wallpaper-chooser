/*
 * Win7「选择桌面背景」主页面（同时承担「锁屏背景」模式）：
 *
 *   标题 / 说明文字
 *   图片位置(L): [来源下拉] [浏览(B)...] [分类(C)...]
 *   ┌ 分组缩略图网格（QScrollArea + 分组卡片流） ┐
 *   图片位置(P): [显示方式下拉]（桌面/锁屏共用）
 *   更改图片时间间隔(N): [轮播下拉]  播放顺序(O): [随机/顺序/倒序]（仅桌面模式）
 *   取消 / 保存修改（由 PickerWidget 提供）
 *
 * 交互：
 *  - 单击缩略图立即应用（桌面模式 / 锁屏模式由 setTarget 决定）
 *  - 右键缩略图可加入/移出用户自定义分类
 *  - 「多选」进入批量管理模式：自定义壁纸右上角出现复选框，可多选后批量
 *    加入一个或多个分类、或删除；系统壁纸不可勾选，退出多选后恢复单击应用
 *  - 「分类(C)...」新建、重命名、删除分类，分类写入用户配置持久化
 *  - 顶部「图片位置」来源同时作为轮播来源，与底部「播放顺序」一起持久化到
 *    slideshow.json（由 gxde-daemon 的 wallpaper-slideshow 插件读取并调度）；
 *    轮播间隔策略仍写 gsettings（仅桌面模式）
 *  - 「浏览」可选文件夹（加入来源并持久化，重开后仍在；系统壁纸/自定义壁纸库及
 *    其祖先/子目录为保留目录，拒绝添加）或单个图片/动态壁纸（入库并立即应用）；
 *    已添加文件夹的来源也可在「浏览」菜单中移除（仅移除来源，不删除磁盘文件）；
 *    拖入图片/动态壁纸直接应用，拖入文件夹等同「浏览文件夹」
 *  - 锁屏模式支持图片与视频：视频沿用桌面视频的缩略图/播放角标，经
 *    gxde-lock 按原路径引用；图片由 gxde-lock 保存静态副本供 gxdm
 *    （gxdm 不改、不播放视频）
 */
#pragma once

#include "wallpaperentry.h"

#include <QSet>
#include <QUrl>
#include <QWidget>

class QAction;
class QCheckBox;
class QComboBox;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace GxdeWallpaper {

class AppearanceClient;
class CategoryStore;
class DisplaySettings;
class DynamicWallpaperClient;
class FolderStore;
class GroupSection;
class LockWallpaperClient;
class SlideshowStore;
class ThumbnailProvider;

enum class WallpaperTarget {
    Desktop,
    LockScreen,
};

class WallpaperPage : public QWidget
{
    Q_OBJECT
public:
    explicit WallpaperPage(AppearanceClient *appearance,
                           DisplaySettings *displaySettings,
                           ThumbnailProvider *thumbnails,
                           DynamicWallpaperClient *dynamicWallpapers,
                           LockWallpaperClient *lockWallpapers,
                           QWidget *parent = nullptr);

    // 载入壁纸列表（D-Bus 失败自动走本地扫描回退）
    void reload();

    // 切换「桌面壁纸 / 锁屏壁纸」目标
    void setTarget(WallpaperTarget target);
    WallpaperTarget target() const { return m_target; }

    // 当前桌面壁纸（应用/外部变更时同步高亮）；空串清除桌面高亮
    void setCurrentWallpaper(const QString &uri);
    // 当前锁屏壁纸（空串 = 未设置覆盖）
    void setCurrentLockWallpaper(const QString &path);

    // 当前生效的视频动态壁纸路径（用于同步视频项高亮；空串=未启用）
    QString currentDynamicWallpaper() const { return m_currentDynamicPath; }

    // 锁屏是否跟随轮播（slideshow.json lockFollow）
    bool lockFollow() const;
    void setLockFollow(bool enabled);

signals:
    void wallpaperApplied(const QString &uri);
    void dynamicWallpaperApplied(const QString &path);

private slots:
    void rebuildGroups();
    void onThumbnailReady(const QString &path, const QPixmap &pixmap);
    void applyWallpaper(const QString &path);

    // 纯色壁纸：自定义颜色入口右键删除
    void showSolidContextMenu(const QString &path, const QPoint &globalPos);

    // 自定义壁纸删除（右键菜单）
    void deleteWallpaper(const QString &path);

    // 多选模式
    void setSelectionMode(bool on);
    void toggleSelectionMode() { setSelectionMode(!m_selectionMode); }
    void onItemSelectionToggled(const QString &path, bool checked);
    void updateSelectionUi();
    void deleteSelectedWallpapers();
    // 批量归类：勾选多个分类应用到全部选中壁纸
    void showSelectionCategoryDialog();
    void createCategoryForSelected();

private:
    void buildChrome(); // 标题/说明/来源行/底部选项行
    void updateTargetUi();
    void updateSubtitleText();
    void populateSources();
    void browseFolder();        // 「浏览」→ 选择文件夹加入来源
    void browseWallpaperFile(); // 「浏览」→ 选择单个图片/动态壁纸并立即应用
    // 移除当前文件夹来源（仅移除来源记录与扫描条目，不删除磁盘文件）
    void removeCurrentFolderSource();
    // 按当前来源过滤状态更新「移除当前文件夹来源」菜单项可用性
    void updateFolderActions();
    // 把持久化文件夹来源的扫描结果并入条目列表并统一来源/分组
    QList<WallpaperEntry> mergeFolderEntries(const QList<WallpaperEntry> &base) const;
    // 轮播来源/顺序配置：从 slideshow.json 恢复来源并校验可用性
    void restoreSlideshowSource();
    // 当前来源持久化到 slideshow.json（UI data "" → settings "all"）
    void persistSlideshowSource();
    // 把 settings 来源解析为当前可用的来源（分类/文件夹不存在返回空串）
    QString resolveAvailableSlideshowSource(const QString &settingsSource) const;

    // 分类管理 / 右键归类
    void showCategoryMenu();
    void showItemContextMenu(const QString &path, const QPoint &globalPos);
    // 自定义壁纸库内的壁纸条目可直接删除（右键菜单可用）
    bool canDeleteWallpaper(const QString &path) const;
    // 删除单张壁纸文件并同步分类/条目列表；返回 false 表示文件删除失败
    bool removeWallpaperFile(const QString &path);
    QString promptCategoryName(const QString &title,
                               const QString &initial = QString());
    void createCategoryInteractive();
    void createCategoryForPath(const QString &path);
    void renameCategoryInteractive(const QString &name);
    void deleteCategoryInteractive(const QString &name);
    void refreshCategories();

    // 「浏览文件夹」与拖入文件夹共用：扫描目录、加入来源并切换过滤
    void addDirectorySource(const QString &dir);
    // 「浏览选择文件」与拖入文件共用：图片入库、加入列表、切换来源并应用
    void applyExternalWallpaper(const QString &pathOrUrl);
    // 手动设置桌面壁纸时写入原始来源路径标记（锁屏/纯色/无效路径不写）
    void recordManualSourceForDesktop(const QString &originalPath);

    void showDropOverlay(); // 拖拽悬停提示遮罩
    QString firstDroppablePath(const QList<QUrl> &urls) const;
    bool isLockTarget() const { return m_target == WallpaperTarget::LockScreen; }
    void syncLockFollowCheck();
    QString currentHighlightPath() const;
    void updateHighlight();

    // 纯色壁纸
    void loadCustomSolidColors();
    void saveCustomSolidColors();
    QColor pickCustomColor();
    QList<WallpaperEntry> buildSolidEntries() const;

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    AppearanceClient *m_appearance;
    DisplaySettings *m_displaySettings;
    ThumbnailProvider *m_thumbnails;
    DynamicWallpaperClient *m_dynamicWallpapers;
    LockWallpaperClient *m_lockWallpapers;
    CategoryStore *m_categories;
    FolderStore *m_folders;
    SlideshowStore *m_slideshow;

    QList<WallpaperEntry> m_entries;
    WallpaperTarget m_target = WallpaperTarget::Desktop;
    QString m_currentUri;        // 桌面静态壁纸
    QString m_currentDynamicPath; // 桌面视频壁纸
    QString m_currentLockPath;   // 锁屏壁纸
    QString m_sourceFilter;      // 空 = 全部；category:<name> = 用户分类
    QString m_currentSolidPath;   // 当前生效的纯色虚拟路径（空=非纯色）
    QList<QColor> m_customSolidColors; // 用户自定义纯色（持久化）

    QComboBox *m_sourceCombo = nullptr;
    QComboBox *m_methodCombo = nullptr;
    QComboBox *m_intervalCombo = nullptr;
    QComboBox *m_orderCombo = nullptr;
    QCheckBox *m_lockFollowCheck = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_subtitleLabel = nullptr;
    QLabel *m_sourceLabel = nullptr;
    QPushButton *m_categoryBtn = nullptr;
    QPushButton *m_selectBtn = nullptr;
    QAction *m_browseFileAction = nullptr;
    QAction *m_removeFolderSourceAction = nullptr;
    QWidget *m_optionsBar = nullptr;
    QWidget *m_slideshowOptions = nullptr;
    QWidget *m_selectionBar = nullptr;
    QLabel *m_selectionLabel = nullptr;
    QPushButton *m_addToCategoryBtn = nullptr;
    QPushButton *m_deleteSelectedBtn = nullptr;
    bool m_selectionMode = false;
    QSet<QString> m_selectedPaths;
    QScrollArea *m_scroll = nullptr;
    QWidget *m_scrollContent = nullptr;
    QVBoxLayout *m_scrollLayout = nullptr;
    QVBoxLayout *m_rootLayout = nullptr; // buildChrome 写入（QWidget::layout() 是基类）
    QList<GroupSection *> m_groups;
    QLabel *m_dropOverlay = nullptr;
};

} // namespace GxdeWallpaper
