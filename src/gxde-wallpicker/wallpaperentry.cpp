#include "wallpaperentry.h"

#include <QCryptographicHash>
#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QGSettings>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QSaveFile>
#include <QScreen>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace GxdeWallpaper {

static const char *kSolidPrefix = "solidcolor:";

static const char *kImagePatterns[] = {
    "*.jpg", "*.jpeg", "*.png", "*.bmp", "*.tiff", "*.tif", "*.gif",
};

static const char *kVideoPatterns[] = {
    "*.mp4", "*.mkv", "*.webm", "*.avi", "*.mov", "*.m4v",
    "*.mpg", "*.mpeg", "*.wmv", "*.flv", "*.ts", "*.3gp", "*.ogv",
};

static QStringList nameFilters(const char *const *patterns, size_t count)
{
    QStringList filters;
    for (size_t i = 0; i < count; ++i)
        filters << QString::fromLatin1(patterns[i]);
    return filters;
}

QStringList imageNameFilters()
{
    return nameFilters(kImagePatterns, sizeof(kImagePatterns) / sizeof(kImagePatterns[0]));
}

QStringList videoNameFilters()
{
    return nameFilters(kVideoPatterns, sizeof(kVideoPatterns) / sizeof(kVideoPatterns[0]));
}

static QStringList systemWallpaperRoots()
{
    QStringList roots{
        QStringLiteral("/usr/share/wallpapers"),
        QStringLiteral("/usr/local/share/wallpapers"),
        QStringLiteral("/usr/share/backgrounds"),
        QStringLiteral("/usr/local/share/backgrounds"),
    };
    const QString genericData =
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    roots << genericData + QStringLiteral("/wallpapers")
          << genericData + QStringLiteral("/backgrounds");
    return roots;
}

QString wallpaperLibraryDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/deepin/dde-daemon/appearance/custom-wallpapers");
}

QString localPathOf(const QString &pathOrUrl)
{
    const QUrl url(pathOrUrl);
    return url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
}

// 规范化本地路径：解析符号链接；不存在时回退为清理后的绝对路径。
static QString normalizedLocalPath(const QString &pathOrUrl)
{
    const QString local = localPathOf(pathOrUrl);
    if (local.isEmpty())
        return QString();

    const QFileInfo info(local);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

// 判断路径是否位于根目录之下（含任意层级子目录，不含根目录自身）。
static bool pathUnderRoot(const QString &path, const QString &root)
{
    if (path.isEmpty() || root.isEmpty())
        return false;
    if (root == QLatin1String("/"))
        return path.startsWith(QLatin1Char('/'));
    return path.startsWith(root + QLatin1Char('/'));
}

// 文件夹来源的分组名：取根目录名。
static QString folderGroupName(const QString &root)
{
    const QString name = QFileInfo(root).fileName();
    return name.isEmpty() ? root : name;
}

// 系统壁纸根目录 + 自定义壁纸库：扫描到这些目录（及其子目录）时保留自然归属。
static QStringList reservedWallpaperSourceRoots()
{
    QStringList roots = systemWallpaperRoots();
    roots << wallpaperLibraryDir();
    return roots;
}

static bool pathInsideOrEqualRoot(const QString &path, const QString &root)
{
    return path == root || pathUnderRoot(path, root);
}

// 额外保护锚点：即使 XDG_CONFIG_HOME/XDG_DATA_HOME 被重定向，也保护 $HOME、
// ~/.config 以及当前 XDG 配置/数据目录本身及其祖先。
static QStringList protectedWallpaperAnchors()
{
    const QString home = QDir::homePath();
    return {
        home,
        home + QStringLiteral("/.config"),
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation),
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation),
    };
}

bool isReservedWallpaperDir(const QString &dirPath)
{
    const QString dir = normalizedLocalPath(dirPath);
    if (dir.isEmpty())
        return false;

    // 系统壁纸根目录与自定义壁纸库：等于、位于其内，或是它们的祖先，均视为保留
    for (const QString &rootPath : reservedWallpaperSourceRoots()) {
        const QString root = normalizedLocalPath(rootPath);
        if (!root.isEmpty()
                && (pathInsideOrEqualRoot(dir, root) || pathUnderRoot(root, dir)))
            return true;
    }

    // 额外保护锚点：目录本身或其祖先（如 /、$HOME、~/.config）均视为保留；
    // 锚点内部其它普通目录（如 ~/Pictures）不受影响。
    for (const QString &anchorPath : protectedWallpaperAnchors()) {
        const QString anchor = normalizedLocalPath(anchorPath);
        if (!anchor.isEmpty()
                && (dir == anchor || pathUnderRoot(anchor, dir)))
            return true;
    }
    return false;
}

// 文件 md5（拷入库时作文件名）
static QString fileMd5(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();

    QCryptographicHash hash(QCryptographicHash::Md5);
    hash.addData(&file);
    return QString::fromLatin1(hash.result().toHex());
}

// ---------------------------------------------------------------------------
// 自定义壁纸库 retention v1
//
// 与 deepin-daemon / 桌面面板保持同一策略：
//  - 管理对象：custom-wallpapers 顶层常规文件中的图片/视频（扩展名白名单，
//    不含目录/符号链接/未知文件），图片+视频合计上限 10 个；
//  - pinned（永不自动删除）：gsettings com.deepin.dde.appearance background-uris
//    的全部本地路径、桌面面板当前动态壁纸恢复配置里的视频、categories.json 中
//    库内 paths、以及本次 persist 的 keep 路径；
//  - 非 pinned 按 mtime 从旧到新删除，直到总数不超过 10（pin 数量超过 10 时
//    不再保留任何非 pinned）；复用已有库内文件时更新 mtime；
//  - 删除失败仅 qWarning，不阻断壁纸应用。
// ---------------------------------------------------------------------------

static const int kCustomWallpaperRetentionLimit = 10;
// 大文件（>= 100 MiB）不拷入自定义壁纸库：避免轮播/手动大图撑爆配置目录，
// 直接引用原路径（原文件移动或删除后引用失效）。
static const qint64 kCustomWallpaperCopySizeLimit = 100LL * 1024 * 1024;

static bool isManagedLibraryMediaFile(const QFileInfo &info)
{
    if (!info.isFile() || info.isSymLink())
        return false;

    static const QSet<QString> managedSuffixes = {
        QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"),
        QStringLiteral("bmp"), QStringLiteral("tiff"), QStringLiteral("tif"),
        QStringLiteral("gif"),
        QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("webm"),
        QStringLiteral("avi"), QStringLiteral("mov"), QStringLiteral("m4v"),
        QStringLiteral("mpg"), QStringLiteral("mpeg"), QStringLiteral("wmv"),
        QStringLiteral("flv"), QStringLiteral("ts"), QStringLiteral("3gp"),
        QStringLiteral("ogv"),
    };
    return managedSuffixes.contains(info.suffix().toLower());
}

static void updateLibraryFileMtime(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite)) {
        qWarning("custom wallpaper retention: cannot open %s to update mtime",
                 qPrintable(path));
        return;
    }
    if (!file.setFileTime(QDateTime::currentDateTime(),
                          QFileDevice::FileModificationTime))
        qWarning("custom wallpaper retention: failed to update mtime for %s",
                 qPrintable(path));
}

static QSet<QString> customWallpaperPinnedPaths(const QString &keepPath)
{
    QSet<QString> pins;
    const auto addPin = [&pins](const QString &rawPath) {
        if (rawPath.isEmpty())
            return;
        const QString local = localPathOf(rawPath);
        if (local.isEmpty() || !QDir::isAbsolutePath(local))
            return;
        const QString normalized = normalizedLocalPath(local);
        if (!normalized.isEmpty())
            pins.insert(normalized);
    };

    // 1) gsettings background-uris 的全部本地路径（所有工作区）
    static const char *kAppearanceSchema = "com.deepin.dde.appearance";
    if (QGSettings::isSchemaInstalled(kAppearanceSchema)) {
        QGSettings settings(kAppearanceSchema);
        const QStringList uris =
            settings.get(QStringLiteral("background-uris")).toStringList();
        for (const QString &uri : uris)
            addPin(uri);
    }

    // 2) 当前视频动态壁纸恢复配置里的视频路径
    QFile dynamicFile(QDir::homePath()
        + QStringLiteral("/.config/GXDE/dde-file-manager/dynamicWallpaper"));
    if (dynamicFile.open(QIODevice::ReadOnly)) {
        const QString videoPath =
            QString::fromUtf8(dynamicFile.readAll()).trimmed();
        addPin(videoPath);
    }

    // 3) categories.json 中的库内 paths（绝对路径）
    QFile categoriesFile(
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/GXDE/gxde-wallpaper-chooser/categories.json"));
    if (categoriesFile.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(categoriesFile.readAll());
        const QJsonArray categories =
            doc.object().value(QStringLiteral("categories")).toArray();
        for (const QJsonValue &categoryValue : categories) {
            const QJsonArray paths =
                categoryValue.toObject().value(QStringLiteral("paths")).toArray();
            for (const QJsonValue &pathValue : paths) {
                const QString path = pathValue.toString();
                if (QDir::isAbsolutePath(path))
                    addPin(path);
            }
        }
    }

    // 4) 本次 persist 的 keep 路径（防御性保留）
    addPin(keepPath);
    return pins;
}

static void runCustomWallpaperRetention(const QString &keepPath)
{
    const QDir libraryDir(wallpaperLibraryDir());
    if (!libraryDir.exists())
        return;

    const QSet<QString> pins = customWallpaperPinnedPaths(keepPath);

    struct ManagedFile {
        QString path;
        QString name;
        qint64 mtimeMs = 0;
    };
    QList<ManagedFile> pinnedFiles;
    QList<ManagedFile> unpinnedFiles;

    const QFileInfoList entries =
        libraryDir.entryInfoList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
    for (const QFileInfo &info : entries) {
        if (!isManagedLibraryMediaFile(info))
            continue;
        const QString normalized = normalizedLocalPath(info.absoluteFilePath());
        if (normalized.isEmpty())
            continue;
        ManagedFile file;
        file.path = info.absoluteFilePath();
        file.name = info.fileName();
        file.mtimeMs = info.lastModified().toMSecsSinceEpoch();
        if (pins.contains(normalized))
            pinnedFiles << file;
        else
            unpinnedFiles << file;
    }

    const int allowedUnpinned =
        qMax(0, kCustomWallpaperRetentionLimit - int(pinnedFiles.size()));
    if (unpinnedFiles.size() <= allowedUnpinned)
        return;

    std::sort(unpinnedFiles.begin(), unpinnedFiles.end(),
              [](const ManagedFile &a, const ManagedFile &b) {
                  if (a.mtimeMs != b.mtimeMs)
                      return a.mtimeMs < b.mtimeMs;
                  return a.name < b.name;
              });
    const int removeCount = int(unpinnedFiles.size()) - allowedUnpinned;
    for (int i = 0; i < removeCount; ++i) {
        const QString path = unpinnedFiles.at(i).path;
        if (!QFile::remove(path))
            qWarning("custom wallpaper retention: failed to remove %s",
                     qPrintable(path));
    }
}

QString persistWallpaperToLibrary(const QString &pathOrUrl)
{
    const QString path = localPathOf(pathOrUrl);
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable())
        return path;

    const QString canonical = info.canonicalFilePath().isEmpty()
        ? path : info.canonicalFilePath();

    // 已在库内：与面板/daemon 一致，先按库内文件处理——不拷贝、更新 mtime
    // （最近使用不被淘汰）并执行 retention（库内大文件同样刷新与清理）
    const QString library = wallpaperLibraryDir();
    const QString libraryCanonical = QDir(library).canonicalPath();
    if (!libraryCanonical.isEmpty()
            && canonical.startsWith(libraryCanonical + QLatin1Char('/'))) {
        updateLibraryFileMtime(canonical);
        runCustomWallpaperRetention(canonical);
        return canonical;
    }

    // 库外大文件不复制，直接引用原路径（也不触发 retention）
    if (info.size() >= kCustomWallpaperCopySizeLimit)
        return canonical;

    static const char *systemDirs[] = {
        "/usr/share/wallpapers", "/usr/local/share/wallpapers",
        "/usr/share/backgrounds", "/usr/local/share/backgrounds",
    };
    for (const char *dir : systemDirs) {
        const QString systemCanonical = QDir(QLatin1String(dir)).canonicalPath();
        if (!systemCanonical.isEmpty()
                && canonical.startsWith(systemCanonical + QLatin1Char('/')))
            return canonical;
    }

    const QString md5 = fileMd5(canonical);
    if (md5.isEmpty())
        return canonical;

    if (!QDir().mkpath(library))
        return canonical;

    const QString ext = info.suffix().isEmpty()
        ? QString() : QLatin1Char('.') + info.suffix();
    const QString dest = library + QLatin1Char('/') + md5 + ext;
    if (QFileInfo::exists(dest)) {
        updateLibraryFileMtime(dest);
        runCustomWallpaperRetention(dest);
        return dest;
    }

    if (!QFile::copy(canonical, dest))
        return canonical;

    // 新拷贝文件按“最近使用”刷新 mtime，再按统一策略清理旧的非 pinned 文件
    updateLibraryFileMtime(dest);
    runCustomWallpaperRetention(dest);
    return dest;
}

QString manualWallpaperSourceFilePath()
{
    // 与桌面面板写 dynamicWallpaper 保持一致：固定落在 $HOME/.config（不随
    // XDG_CONFIG_HOME 重定向）；插件同时兼容读取 XDG 路径。
    return QDir::homePath()
        + QStringLiteral("/.config/GXDE/dde-file-manager/lastWallpaperSource.json");
}

bool recordManualWallpaperSource(const QString &originalPath, const QString &kind)
{
    const QString canonical = normalizedLocalPath(originalPath);
    if (canonical.isEmpty() || !QFileInfo(canonical).isFile())
        return false;

    // kind 按实际内容判定；仅当内容探测失败时回退调用方传入的合法 kind
    QString actualKind;
    if (isVideoFile(canonical))
        actualKind = QStringLiteral("video");
    else if (isImageFile(canonical))
        actualKind = QStringLiteral("image");
    else if (kind == QLatin1String("image") || kind == QLatin1String("video"))
        actualKind = kind;
    if (actualKind.isEmpty())
        return false;

    const QString filePath = manualWallpaperSourceFilePath();
    if (!QDir().mkpath(QFileInfo(filePath).absolutePath())) {
        qWarning("manual wallpaper marker: cannot create directory for %s",
                 qPrintable(filePath));
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("path"), canonical);
    root.insert(QStringLiteral("kind"), actualKind);
    root.insert(QStringLiteral("updated"), QDateTime::currentMSecsSinceEpoch());

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning("manual wallpaper marker: cannot open %s", qPrintable(filePath));
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        qWarning("manual wallpaper marker: failed to commit %s", qPrintable(filePath));
        return false;
    }
    return true;
}

bool isVideoFile(const QString &path)
{
    if (!QFileInfo(path).isFile())
        return false;

    return QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent)
        .name().startsWith(QStringLiteral("video/"));
}

bool isImageFile(const QString &path)
{
    if (!QFileInfo(path).isFile())
        return false;

    return QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent)
        .name().startsWith(QStringLiteral("image/"));
}

bool isSupportedWallpaperFile(const QString &path)
{
    return isImageFile(path) || isVideoFile(path);
}

void classifyEntry(WallpaperEntry &entry)
{
    const QString path = entry.path;
    const QString library = QDir(wallpaperLibraryDir()).canonicalPath();

    if (!library.isEmpty() && QDir(path).canonicalPath().startsWith(library)) {
        entry.sourceKey = QStringLiteral("custom");
        entry.group = QStringLiteral("Custom Wallpapers");
        return;
    }

    for (const QString &root : systemWallpaperRoots()) {
        const QString canonicalRoot = QDir(root).canonicalPath();
        if (!canonicalRoot.isEmpty() && path.startsWith(canonicalRoot + QLatin1Char('/'))) {
            entry.sourceKey = QStringLiteral("system");
            // 分组取壁纸根目录下的一级子目录名（如 deepin、Joy）；
            // 直接位于根目录的文件归入根目录名分组。
            QString rel = path.mid(canonicalRoot.size() + 1);
            const int slash = rel.indexOf(QLatin1Char('/'));
            if (slash >= 0)
                entry.group = rel.left(slash);
            else
                entry.group = QFileInfo(canonicalRoot).fileName();
            return;
        }
    }

    // 其余（未注册来源文件夹的散落文件等）：按父目录名分组
    const QString dir = QFileInfo(path).absolutePath();
    entry.sourceKey = QStringLiteral("dir:") + dir;
    entry.group = QFileInfo(dir).fileName();
}

static WallpaperEntry makeEntry(const QString &pathOrUrl, bool deletable)
{
    WallpaperEntry e;
    e.path = localPathOf(pathOrUrl);
    e.uri = QUrl::fromLocalFile(e.path).toString();
    e.deletable = deletable;
    e.isVideo = isVideoFile(e.path);
    classifyEntry(e);
    return e;
}

WallpaperEntry entryForFile(const QString &pathOrUrl)
{
    return makeEntry(pathOrUrl, false);
}

QList<WallpaperEntry> parseListReply(const QString &replyJson)
{
    QList<WallpaperEntry> result;
    const QJsonDocument doc = QJsonDocument::fromJson(replyJson.toUtf8());
    if (!doc.isArray())
        return result;

    for (const QJsonValue &v : doc.array()) {
        const QJsonObject obj = v.toObject();
        const QString id = obj.value(QStringLiteral("Id")).toString();
        if (id.isEmpty())
            continue;
        result.append(makeEntry(id, obj.value(QStringLiteral("Deletable")).toBool()));
    }
    return result;
}

static void appendScan(const QString &root, bool recursive, const QStringList &filters,
                       bool isVideo, bool deletable, QList<WallpaperEntry> &out,
                       QSet<QString> &seen)
{
    QDir dir(root);
    if (!dir.exists())
        return;

    QDirIterator it(root, filters,
                    recursive ? (QDir::Files | QDir::Readable | QDir::Hidden)
                              : (QDir::Files | QDir::Readable | QDir::Hidden),
                    recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString canonical = QFileInfo(path).canonicalFilePath();
        if (canonical.isEmpty() || seen.contains(canonical))
            continue;
        seen.insert(canonical);
        WallpaperEntry e = makeEntry(path, deletable);
        e.isVideo = isVideo;
        out.append(e);
    }
}

// 自定义壁纸库内的视频动态壁纸（Deletable 标记与库内其它条目一致）。
// daemon List 只返回库内图片，历史动态壁纸靠这里补进列表。
QList<WallpaperEntry> scanLibraryDynamicWallpapers()
{
    QList<WallpaperEntry> result;
    QSet<QString> seen;
    appendScan(wallpaperLibraryDir(), true, videoNameFilters(), true, true,
               result, seen);
    return result;
}

QList<WallpaperEntry> scanLocalWallpapers()
{
    QList<WallpaperEntry> result;
    QSet<QString> seen;

    // 自定义壁纸库（图片+视频）标记 Deletable，与 daemon List 行为一致
    const QString library = wallpaperLibraryDir();
    appendScan(library, true, imageNameFilters(), false, true, result, seen);
    appendScan(library, true, videoNameFilters(), true, true, result, seen);

    for (const QString &root : systemWallpaperRoots()) {
        appendScan(root, true, imageNameFilters(), false, false, result, seen);
        // 视频动态壁纸排在同目录图片之后
        appendScan(root, true, videoNameFilters(), true, false, result, seen);
    }

    return result;
}

QList<WallpaperEntry> scanDirectory(const QString &dirPath)
{
    const QString root = normalizedLocalPath(dirPath);
    QList<WallpaperEntry> result;
    if (root.isEmpty())
        return result;

    // 保留目录的祖先（/、$HOME、~/.config 等）不递归扫描：老数据/手工编辑的
    // folders.json 即便含这类目录，也不应扫描整个文件系统或主目录。
    bool insideReservedSource = false;
    for (const QString &rootPath : reservedWallpaperSourceRoots()) {
        const QString reserved = normalizedLocalPath(rootPath);
        if (!reserved.isEmpty() && pathInsideOrEqualRoot(root, reserved)) {
            insideReservedSource = true;
            break;
        }
    }
    if (isReservedWallpaperDir(root) && !insideReservedSource)
        return result;

    QSet<QString> seen;
    appendScan(root, true, imageNameFilters(), false, false, result, seen);
    appendScan(root, true, videoNameFilters(), true, false, result, seen);

    // 系统壁纸根目录/自定义壁纸库（及其子目录）内的条目保留自然 system/custom 归属，
    // 即使 folders.json 老数据/手工编辑包含这些保留目录，也不劫持来源。
    if (insideReservedSource)
        return result;

    // 一个已添加文件夹（含所有子目录）统一归属 dir:<根目录>、group 取根目录名；
    // 避免递归扫描时按直接父目录拆成多个 dir: 来源，过滤根目录时匹配不到子目录图片。
    const QString sourceKey = QStringLiteral("dir:") + root;
    const QString group = folderGroupName(root);
    for (WallpaperEntry &entry : result) {
        entry.sourceKey = sourceKey;
        entry.group = group;
    }
    return result;
}

void applyFolderRoots(QList<WallpaperEntry> &entries, const QStringList &folderRoots)
{
    if (entries.isEmpty())
        return;

    // 自然归属为 system/custom 的条目永远不被文件夹来源改写；同时把历史上可能
    // 被错误标成 dir: 的这类条目恢复回自然归属（老数据/手工编辑等情况）。
    for (WallpaperEntry &entry : entries) {
        if (isSolidColorPath(entry.path))
            continue;
        WallpaperEntry natural = entry;
        classifyEntry(natural);
        if (natural.sourceKey == QLatin1String("system")
                || natural.sourceKey == QLatin1String("custom")) {
            entry.sourceKey = natural.sourceKey;
            entry.group = natural.group;
        }
    }

    if (folderRoots.isEmpty())
        return;

    // 规范化并去重；按路径长度降序排列，嵌套注册时取最具体的根目录
    QStringList roots;
    for (const QString &folderRoot : folderRoots) {
        const QString root = normalizedLocalPath(folderRoot);
        // 保留目录（系统壁纸/自定义壁纸库及其祖先/子目录）不作为文件夹来源参与归类
        if (!root.isEmpty() && !isReservedWallpaperDir(root) && !roots.contains(root))
            roots << root;
    }
    if (roots.isEmpty())
        return;
    std::sort(roots.begin(), roots.end(), [](const QString &a, const QString &b) {
        return a.size() > b.size();
    });

    for (WallpaperEntry &entry : entries) {
        if (isSolidColorPath(entry.path))
            continue;

        const QString canonical = normalizedLocalPath(entry.path);
        // 条目本身可能是符号链接：同时按未解析的绝对路径匹配根目录
        const QString absolute = QDir::cleanPath(
            QFileInfo(localPathOf(entry.path)).absoluteFilePath());
        for (const QString &root : roots) {
            if (pathUnderRoot(canonical, root) || pathUnderRoot(absolute, root)) {
                // 自然归属 system/custom 的条目已在上面恢复并跳过；其余归到 dir:<根>
                if (entry.sourceKey == QLatin1String("system")
                        || entry.sourceKey == QLatin1String("custom"))
                    break;
                entry.sourceKey = QStringLiteral("dir:") + root;
                entry.group = folderGroupName(root);
                break;
            }
        }
    }
}

static QString entryDedupKey(const QString &path)
{
    // 纯色壁纸是虚拟路径，不能按文件系统规范化
    if (isSolidColorPath(path))
        return path;
    return normalizedLocalPath(path);
}

QList<WallpaperEntry> mergeEntries(const QList<WallpaperEntry> &a,
                                   const QList<WallpaperEntry> &b)
{
    QList<WallpaperEntry> result = a;
    QSet<QString> seen;
    for (const WallpaperEntry &e : a)
        seen.insert(entryDedupKey(e.path));
    for (const WallpaperEntry &e : b) {
        const QString key = entryDedupKey(e.path);
        if (seen.contains(key))
            continue;
        seen.insert(key);
        result.append(e);
    }
    return result;
}

// ---------------------------------------------------------------------------
// 纯色壁纸
// ---------------------------------------------------------------------------

bool isSolidColorPath(const QString &path)
{
    return path.startsWith(QLatin1String(kSolidPrefix));
}

bool isCustomColorPath(const QString &path)
{
    return path == QLatin1String(kSolidPrefix) + QLatin1String("custom");
}

QColor solidColorOf(const QString &path)
{
    const QString hex = path.mid(int(strlen(kSolidPrefix)));
    return QColor(hex);
}

QString solidColorEntryPath(const QColor &color)
{
    return QLatin1String(kSolidPrefix) + color.name(QColor::HexRgb);
}

QString customColorEntryPath()
{
    return QLatin1String(kSolidPrefix) + QLatin1String("custom");
}

// 纯色 PNG 落盘目录（与自定义壁纸库分离，避免被当成普通壁纸扫描进列表）
static QString solidColorBaseDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/GXDE/gxde-wallpaper-chooser/solid-wallpapers");
}

QString generateSolidColorWallpaper(const QColor &color)
{
    if (!color.isValid())
        return QString();

    const QString dir = solidColorBaseDir();
    if (!QDir().mkpath(dir))
        return QString();

    const QString hex = color.name(QColor::HexRgb).mid(1); // RRGGBB
    const QString path =
        dir + QStringLiteral("/solid-") + hex + QStringLiteral(".png");
    if (QFileInfo::exists(path))
        return path;

    // 按主屏分辨率生成，使任意「图片位置」填充方式都能铺满整屏纯色
    QSize size(256, 256);
    if (auto *screen = QGuiApplication::primaryScreen())
        size = screen->geometry().size();
    if (size.isEmpty() || size.width() < 16 || size.height() < 16)
        size = QSize(1920, 1080);

    QImage img(size, QImage::Format_RGB32);
    img.fill(color.rgb());
    return img.save(path, "PNG") ? path : QString();
}

QString solidColorPathFromGeneratedFile(const QString &localPath)
{
    const QString base = solidColorBaseDir() + QStringLiteral("/solid-");
    if (localPath.startsWith(base) && localPath.endsWith(QLatin1String(".png"))) {
        const QString hex =
            localPath.mid(base.size(), localPath.size() - base.size() - 4);
        const QColor color(QLatin1Char('#') + hex);
        if (color.isValid())
            return solidColorEntryPath(color);
    }
    return QString();
}

} // namespace GxdeWallpaper
