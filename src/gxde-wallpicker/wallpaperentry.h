/*
 * 壁纸条目数据与来源/分组辅助函数。
 *
 * 来源（source）决定顶部「图片位置」下拉的过滤：
 *   all    所有壁纸
 *   system 系统壁纸目录（/usr/share/wallpapers、/usr/share/backgrounds 等）
 *   custom daemon 自定义壁纸库（~/.config/deepin/dde-daemon/appearance/custom-wallpapers）
 *   dir:…  用户通过「浏览」添加并持久化的目录（含其所有子目录）
 *
 * 分组（group）决定网格内的分组标题：
 *   - 系统壁纸取壁纸根目录下的一级子目录名；
 *   - 自定义壁纸库统一显示为「自定义壁纸」；
 *   - 用户添加的文件夹来源（dir:…）统一取该根目录的目录名；
 *   - 其余散落文件按文件父目录名分组。
 */
#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

namespace GxdeWallpaper {

struct WallpaperEntry {
    QString uri;       // file:///… 形式，Set("background") 直接使用
    QString path;      // 本地路径
    bool deletable = false; // daemon List 的 Deletable 标记
    bool isVideo = false;   // 视频壁纸（桌面走面板 DBus，锁屏走 gxde-lock）
    QString sourceKey; // all/system/custom/dir:<path>
    QString group;     // 分组显示名
};

// 解析 daemon List("background") 返回的 JSON 字符串（[{Id, Deletable}, …]），
// 并填充 sourceKey/group。
QList<WallpaperEntry> parseListReply(const QString &replyJson);

// D-Bus 不可用时的本机扫描回退：扫描系统壁纸目录 + 自定义壁纸库。
QList<WallpaperEntry> scanLocalWallpapers();

// 自定义壁纸库内的视频动态壁纸（daemon List 不返回库内视频，
// 壁纸页用它把历史动态壁纸并入「自定义壁纸」）。
QList<WallpaperEntry> scanLibraryDynamicWallpapers();

// 指定目录扫描（「浏览」添加的来源）：递归扫描所有子目录中的图片/视频，
// 统一归属 dir:<根目录> 来源，group 取根目录名；位于系统壁纸根目录或自定义壁纸库
// 内的条目保留其自然归属（system/custom），不会被改写成 dir:。
QList<WallpaperEntry> scanDirectory(const QString &dirPath);

// 将已添加文件夹（folderRoots）下的条目重新归类（含所有子目录）：
// 统一为 dir:<根目录> 来源、group 取根目录名；嵌套注册时取最具体的根目录。
// 保留目录（系统壁纸根目录、自定义壁纸库及其祖先/子目录）会被忽略；自然归属为
// system/custom 的条目保持不变。用于启动/重载时把 daemon 列表、本地扫描与持久化
// 文件夹扫描结果对齐。
void applyFolderRoots(QList<WallpaperEntry> &entries, const QStringList &folderRoots);

// 为单个文件构造条目（浏览选择/拖入单个图片或动态壁纸时用）。
WallpaperEntry entryForFile(const QString &pathOrUrl);

// 合并两个列表，按规范化（canonical）路径去重（solidcolor: 虚拟路径原样比较）；
// 符号链接/非规范路径指向同一文件时只保留 a 中的条目（a 优先）。
QList<WallpaperEntry> mergeEntries(const QList<WallpaperEntry> &a,
                                   const QList<WallpaperEntry> &b);

// 来源分类：给 uri/path 填 sourceKey 与 group。
void classifyEntry(WallpaperEntry &entry);

// 自定义壁纸库目录（与 daemon background 包一致）。
QString wallpaperLibraryDir();

// 保留目录判断：系统壁纸根目录、自定义壁纸库本身及其子目录/祖先目录（含 /、
// $HOME、~/.config 等）以及 XDG 配置/数据目录本身，均不能作为用户文件夹来源。
// 路径会先规范化（canonical；不存在时回退为清理后的绝对路径）。
bool isReservedWallpaperDir(const QString &dirPath);

// 按文件内容(MIME sniffing)判断是否为视频文件，扩展名伪装的普通文件不会误判。
bool isVideoFile(const QString &path);

// 按文件内容(MIME sniffing)判断是否为图片文件。
bool isImageFile(const QString &path);

// 可作为壁纸设置的文件：图片或视频动态壁纸。
bool isSupportedWallpaperFile(const QString &path);

// 文件选择对话框过滤器（「浏览」选择单个文件时用）。
QStringList imageNameFilters();
QStringList videoNameFilters();

// file:// URL → 本地路径（非 URL 原样返回）。
QString localPathOf(const QString &pathOrUrl);

// 把文件拷入自定义壁纸库（md5 命名，已存在直接复用并刷新 mtime），返回库内路径；
// 完成后按统一 retention v1 清理库内顶层旧的非 pinned 图片/视频（保留当前
// background-uris、当前动态壁纸、分类引用与最近 10 个受管理文件）。
// 库内文件（含大文件）优先刷新 mtime 并执行 retention；库外文件大小 >= 100 MiB
// 时不拷贝、不触发 retention，直接返回 canonical 原路径（原文件移动/删除后引用失效）。
// 系统壁纸目录内的文件不拷贝，返回其 canonical 路径；不可读返回原路径。
QString persistWallpaperToLibrary(const QString &pathOrUrl);

// 手动设置桌面壁纸时记录的「原始来源路径」标记（方案 A；供 gxde-daemon 轮播插件
// 自动加入分类/文件夹及建软链接时使用，避免把 custom-wallpapers 缓存当成原始文件）。
// 文件：$HOME/.config/GXDE/dde-file-manager/lastWallpaperSource.json
// 内容：{"version":1,"path":"<canonical 绝对路径>","kind":"image"|"video","updated":<unix ms>}
// 仅手动桌面壁纸写入；锁屏、纯色虚拟条目、轮播内部切换不写。QSaveFile 原子写。
QString manualWallpaperSourceFilePath();
bool recordManualWallpaperSource(const QString &originalPath, const QString &kind);

// 纯色壁纸：用虚拟路径标识，不对应真实文件，缩略图/应用均特判。
// 预设色：solidcolor:#RRGGBB；自定义入口：solidcolor:custom。
bool isSolidColorPath(const QString &path);
bool isCustomColorPath(const QString &path);
QColor solidColorOf(const QString &path);
QString solidColorEntryPath(const QColor &color);
QString customColorEntryPath();

// 生成（已存在则复用）指定颜色的纯色 PNG，返回本地路径；失败返回空串。
// 文件落在独立目录，不进入「自定义壁纸」扫描范围，避免重复成普通壁纸。
QString generateSolidColorWallpaper(const QColor &color);

// 若 localPath 是上述生成的纯色 PNG，反推其虚拟路径；否则返回空串。
// 用于外部/应用回调设置当前壁纸时同步纯色条目高亮。
QString solidColorPathFromGeneratedFile(const QString &localPath);

} // namespace GxdeWallpaper
