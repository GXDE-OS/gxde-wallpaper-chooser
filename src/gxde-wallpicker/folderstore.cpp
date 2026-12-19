#include "folderstore.h"

#include "wallpaperentry.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace GxdeWallpaper {

static const char *kVersionKey = "version";
static const char *kFoldersKey = "folders";

FolderStore::FolderStore(QObject *parent)
    : QObject(parent)
{
    load();
}

QString FolderStore::configFilePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/GXDE/gxde-wallpaper-chooser/folders.json");
}

QString FolderStore::normalizedPath(const QString &pathOrUrl)
{
    const QString local = GxdeWallpaper::localPathOf(pathOrUrl);
    if (local.isEmpty())
        return QString();

    const QFileInfo info(local);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

void FolderStore::load()
{
    m_folders.clear();

    QFile file(configFilePath());
    if (!file.open(QIODevice::ReadOnly))
        return;

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return;

    const QJsonValue foldersValue = doc.object().value(QLatin1String(kFoldersKey));
    if (!foldersValue.isArray())
        return;
    const QJsonArray folders = foldersValue.toArray();

    QStringList rawPaths;
    for (const QJsonValue &value : folders) {
        rawPaths << value.toString();
        const QString path = normalizedPath(value.toString());
        // 剔除老数据/手工编辑混入的保留目录（系统壁纸根目录、自定义壁纸库及其
        // 祖先/子目录，如 /、$HOME、~/.config），避免劫持 system/custom 来源；
        // 同时清理非规范化/重复/无效项。
        if (path.isEmpty() || m_folders.contains(path) || isReservedWallpaperDir(path))
            continue;
        // 保留暂时不可用的目录（如未挂载的移动盘）：扫描为空但来源仍在，
        // 挂载回来后重载即可恢复；不自动丢弃用户添加过的路径。
        m_folders << path;
    }

    // 磁盘内容与清理后的持久化列表不一致时原子写回（保留有效目录及其顺序，
    // 不删除任何磁盘文件）；避免老数据被插件/后续读取继续使用。
    if (rawPaths != m_folders && !save())
        qWarning("FolderStore: failed to rewrite sanitized folders.json");
}

bool FolderStore::save() const
{
    const QString filePath = configFilePath();
    if (!QDir().mkpath(QFileInfo(filePath).absolutePath()))
        return false;

    QJsonObject root;
    root.insert(QLatin1String(kVersionKey), 1);
    root.insert(QLatin1String(kFoldersKey), QJsonArray::fromStringList(m_folders));

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
}

QStringList FolderStore::folders() const
{
    return m_folders;
}

bool FolderStore::contains(const QString &path) const
{
    if (path.isEmpty())
        return false;
    // 先按原样匹配：目录被删除/符号链接失效后仍能识别已保存的来源
    if (m_folders.contains(path))
        return true;
    const QString normalized = normalizedPath(path);
    return !normalized.isEmpty() && m_folders.contains(normalized);
}

bool FolderStore::add(const QString &path)
{
    const QString normalized = normalizedPath(path);
    if (normalized.isEmpty() || !QFileInfo(normalized).isDir()
            || isReservedWallpaperDir(normalized))
        return false;
    if (m_folders.contains(normalized))
        return true;

    m_folders.append(normalized);
    if (!save()) {
        m_folders.removeLast();
        return false;
    }
    emit changed();
    return true;
}

bool FolderStore::remove(const QString &path)
{
    if (path.isEmpty())
        return false;
    const QString normalized = normalizedPath(path);
    int index = m_folders.indexOf(normalized);
    if (index < 0)
        index = m_folders.indexOf(QDir::cleanPath(path));
    if (index < 0)
        index = m_folders.indexOf(path);
    if (index < 0)
        return false;

    const QString removed = m_folders.takeAt(index);
    if (!save()) {
        m_folders.insert(index, removed);
        return false;
    }
    emit changed();
    return true;
}

void FolderStore::reload()
{
    const QStringList previous = m_folders;
    load();
    if (m_folders != previous)
        emit changed();
}

} // namespace GxdeWallpaper
