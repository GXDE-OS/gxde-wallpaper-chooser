#include "wallpaperpage.h"

#include "appearanceclient.h"
#include "categorystore.h"
#include "displaysettings.h"
#include "dynamicwallpaperclient.h"
#include "groupsection.h"
#include "lockwallpaperclient.h"
#include "smoothscroll.h"
#include "thumbnailitem.h"
#include "thumbnailprovider.h"

#include <ddialog.h>
#include <dfiledialog.h>
#include <dinputdialog.h>

#include <QAction>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSet>
#include <QStandardPaths>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

namespace GxdeWallpaper {

// 纯色壁纸预设调色板
static QList<QColor> solidPalette()
{
    return {
        QColor(0, 0, 0),       QColor(255, 255, 255),
        QColor(128, 128, 128), QColor(64, 64, 64),
        QColor(192, 0, 0),     QColor(255, 128, 0),
        QColor(255, 200, 0),   QColor(0, 150, 60),
        QColor(0, 120, 215),   QColor(106, 0, 255),
        QColor(255, 0, 170),   QColor(128, 64, 0),
    };
}

// 预设/自定义纯色条目（虚拟路径，不入分类）
static WallpaperEntry makeSolidEntry(const QColor &color, bool custom = false)
{
    WallpaperEntry e;
    e.path = custom ? customColorEntryPath() : solidColorEntryPath(color);
    e.uri = e.path;
    e.isVideo = false;
    e.sourceKey = QStringLiteral("solid");
    e.group = QStringLiteral("Solid Color Wallpapers");
    return e;
}

// 纯色缩略图：整块填色
static QPixmap solidColorThumbnail(const QColor &color, const QSize &target)
{
    const qreal dpr = qApp ? qApp->devicePixelRatio() : 1.0;
    QPixmap pix(qMax(1, qRound(target.width() * dpr)),
                qMax(1, qRound(target.height() * dpr)));
    pix.fill(color);
    pix.setDevicePixelRatio(dpr);
    return pix;
}

// 自定义颜色入口缩略图：彩虹渐变 + 中心加号，提示「选色」
static QPixmap customColorThumbnail(const QSize &target)
{
    const qreal dpr = qApp ? qApp->devicePixelRatio() : 1.0;
    QPixmap pix(qMax(1, qRound(target.width() * dpr)),
                qMax(1, qRound(target.height() * dpr)));
    pix.setDevicePixelRatio(dpr);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient g(0, 0, pix.width(), pix.height());
    g.setColorAt(0.00, Qt::red);
    g.setColorAt(0.20, Qt::yellow);
    g.setColorAt(0.40, Qt::green);
    g.setColorAt(0.60, Qt::cyan);
    g.setColorAt(0.80, Qt::blue);
    g.setColorAt(1.00, Qt::magenta);
    p.fillRect(QRect(0, 0, pix.width(), pix.height()), g);

    const qreal r = qMin(pix.width(), pix.height()) * 0.22;
    const QPointF c(pix.width() / 2.0, pix.height() / 2.0);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 220));
    p.drawEllipse(c, r, r);
    p.setPen(QPen(Qt::black, qMax(2.0, r * 0.18)));
    const qreal len = r * 0.5;
    p.drawLine(QLineF(c.x() - len, c.y(), c.x() + len, c.y()));
    p.drawLine(QLineF(c.x(), c.y() - len, c.x(), c.y() + len));
    return pix;
}

// 统一使用 DTK 对话框，跟随系统主题/字体/输入法
static void showWarning(QWidget *parent, const QString &title,
                        const QString &message)
{
    Dtk::Widget::DDialog dialog(title, message, parent);
    dialog.setIcon(QIcon::fromTheme(QStringLiteral("dialog-warning")));
    dialog.addButton(QCoreApplication::translate("GxdeWallpaper::WallpaperPage", "OK"),
                     true, Dtk::Widget::DDialog::ButtonRecommend);
    dialog.exec();
}

static bool askConfirm(QWidget *parent, const QString &title,
                       const QString &message, const QString &confirmText)
{
    Dtk::Widget::DDialog dialog(title, message, parent);
    dialog.setIcon(QIcon::fromTheme(QStringLiteral("dialog-warning")));
    dialog.addButton(QCoreApplication::translate("GxdeWallpaper::WallpaperPage", "Cancel"));
    dialog.addButton(confirmText, true, Dtk::Widget::DDialog::ButtonWarning);
    return dialog.exec() == 1;
}

// 轮播间隔选项：显示名 <-> daemon 策略值（秒数 / login / wakeup / 关闭）
// 显示名在运行期用 tr(label) 取，须用 QT_TRANSLATE_NOOP 显式标注，
// 否则 lupdate 提取不到，界面会退回英文；上下文与 WallpaperPage::tr() 一致。
struct IntervalOption {
    const char *label;
    const char *value;
};
static const IntervalOption kIntervals[] = {
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "Off"), ""},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "30 seconds"), "30"},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "1 minute"), "60"},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "5 minutes"), "300"},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "10 minutes"), "600"},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "15 minutes"), "900"},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "30 minutes"), "1800"},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "1 hour"), "3600"},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "On login"), "login"},
    {QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "On wake"), "wakeup"},
};

// 「图片位置(P)」下拉框的填充方式，显示名同样需要显式标注才能被提取。
static const struct {
    WallpaperDisplayMethod method;
    const char *label;
} kMethods[] = {
    {KeepAspectRatioByExpanding, QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "Fill")},
    {IgnoreAspectRatio, QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "Stretch")},
    {KeepAspectRatio, QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "Fit")},
    {Center, QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "Center")},
    {BackgroundSpanned, QT_TRANSLATE_NOOP("GxdeWallpaper::WallpaperPage", "Span screens")},
};

// 壁纸分组标题：内建分组用可翻译的源文案，系统壁纸目录名等按原样显示
static QString groupDisplayName(const QString &group)
{
    if (group == QLatin1String("Custom Wallpapers"))
        return QCoreApplication::translate("GxdeWallpaper::WallpaperPage",
                                           "Custom Wallpapers");
    if (group == QLatin1String("Solid Color Wallpapers"))
        return QCoreApplication::translate("GxdeWallpaper::WallpaperPage",
                                           "Solid Color Wallpapers");
    return group;
}

static QString menuText(QString text)
{
    // QMenu 会把 & 当成助记符，分类名里的 & 需要转义
    return text.replace(QLatin1Char('&'), QLatin1String("&&"));
}

namespace {

// 批量归类对话框里的分类复选框：
// PartiallyChecked 只用于展示「部分选中壁纸已在分类中」，不改动归属；
// 点击时直接切到 Checked（全部加入）或 Unchecked（全部移出），
// 避免 Qt 默认三态循环要点两次才能勾选一个新分类。
class CategoryCheckBox : public QCheckBox
{
public:
    using QCheckBox::QCheckBox;

protected:
    void nextCheckState() override
    {
        setCheckState(checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
    }
};

} // namespace

WallpaperPage::WallpaperPage(AppearanceClient *appearance,
                             DisplaySettings *displaySettings,
                             ThumbnailProvider *thumbnails,
                             DynamicWallpaperClient *dynamicWallpapers,
                             LockWallpaperClient *lockWallpapers,
                             QWidget *parent)
    : QWidget(parent)
    , m_appearance(appearance)
    , m_displaySettings(displaySettings)
    , m_thumbnails(thumbnails)
    , m_dynamicWallpapers(dynamicWallpapers)
    , m_lockWallpapers(lockWallpapers)
    , m_categories(new CategoryStore(this))
{
    loadCustomSolidColors();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 16, 24, 8);
    layout->setSpacing(8);
    m_rootLayout = layout;

    // 接受图片/动态壁纸/文件夹拖入（子控件默认不收拖拽，事件上抛到此）
    setAcceptDrops(true);

    buildChrome();

    connect(m_appearance, &AppearanceClient::wallpapersReady, this,
            [this](const QString &json) {
                m_entries = parseListReply(json);
                // daemon List 不返回库内视频：把历史动态壁纸并入（与库内
                // 图片同属「自定义壁纸」来源/分组），保证重载后仍可见
                m_entries = mergeEntries(m_entries, scanLibraryDynamicWallpapers());
                populateSources();
                rebuildGroups();
            });
    connect(m_appearance, &AppearanceClient::listFailed, this,
            [this](const QString &reason) {
                qWarning("wallpaper list failed (%s), falling back to local scan",
                         qPrintable(reason));
                m_entries = scanLocalWallpapers();
                populateSources();
                rebuildGroups();
            });
    connect(m_thumbnails, &ThumbnailProvider::thumbnailReady, this,
            &WallpaperPage::onThumbnailReady);

    // 当前生效的视频动态壁纸 → 高亮对应卡片；面板重启恢复亦然
    connect(m_dynamicWallpapers, &DynamicWallpaperClient::currentReady, this,
            [this](const QString &path) {
                m_currentDynamicPath = path;
                if (!isLockTarget())
                    updateHighlight();
            });

    // 静态桌面壁纸被应用（含外部变更）时，面板会自动停用动态壁纸
    connect(m_appearance, &AppearanceClient::wallpaperChanged, this,
            [this](const QString &uri) {
                m_currentDynamicPath.clear();
                setCurrentWallpaper(uri);
            });

    // 锁屏壁纸状态由 gxdm（top.gxde.DisplayManager）单独维护
    connect(m_lockWallpapers, &LockWallpaperClient::currentReady, this,
            &WallpaperPage::setCurrentLockWallpaper);
    connect(m_lockWallpapers, &LockWallpaperClient::applied, this,
            [this](const QString &path) { setCurrentLockWallpaper(path); });
}

void WallpaperPage::buildChrome()
{
    // 标题（Win7 蓝色链接风标题）
    // 不用 DTypographyLabel：DTK 6.0.1 在此环境 changeEvent→setFont 无限递归（栈溢出）
    m_titleLabel = new QLabel(tr("Select Desktop Background"), this);
    m_titleLabel->setStyleSheet(QStringLiteral(
        "color: palette(highlight); font-size: 17px; font-weight: 600;"));
    m_rootLayout->addWidget(m_titleLabel);

    m_subtitleLabel = new QLabel(
        tr("Click an image to set it as your desktop background."), this);
    m_subtitleLabel->setStyleSheet(QStringLiteral("color: #606060;"));
    m_rootLayout->addWidget(m_subtitleLabel);

    // 图片位置(L): 来源下拉 + 浏览 + 分类管理
    auto *sourceRow = new QHBoxLayout;
    m_sourceLabel = new QLabel(tr("Picture Location (L):"), this);
    m_sourceCombo = new QComboBox(this);
    m_sourceCombo->setMinimumWidth(200);
    auto *browseBtn = new QPushButton(tr("Browse (B)..."), this);
    m_categoryBtn = new QPushButton(tr("Category (C)..."), this);
    m_categoryBtn->setToolTip(tr("Create, rename or delete custom categories; right-click a wallpaper to add it to a category"));
    m_selectBtn = new QPushButton(tr("Multi-select"), this);
    m_selectBtn->setCheckable(true);
    m_selectBtn->setToolTip(tr("Select multiple custom wallpapers to add them to categories or delete them"));
    sourceRow->addWidget(m_sourceLabel);
    sourceRow->addWidget(m_sourceCombo, 1);
    sourceRow->addSpacing(8);
    sourceRow->addWidget(browseBtn);
    sourceRow->addWidget(m_categoryBtn);
    sourceRow->addWidget(m_selectBtn);
    sourceRow->addStretch();
    m_rootLayout->addLayout(sourceRow);

    // 分组缩略图网格
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::StyledPanel);
    m_scroll->setFrameShadow(QFrame::Sunken);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    enableSmoothScroll(m_scroll);
    m_scrollContent = new QWidget(m_scroll);
    m_scrollLayout = new QVBoxLayout(m_scrollContent);
    m_scrollLayout->setContentsMargins(12, 10, 12, 10);
    m_scrollLayout->setSpacing(0);
    m_scrollLayout->addStretch();
    m_scroll->setWidget(m_scrollContent);
    m_rootLayout->addWidget(m_scroll, 1);

    // 多选操作栏（仅在多选模式显示）
    m_selectionBar = new QWidget(this);
    auto *selectionRow = new QHBoxLayout(m_selectionBar);
    selectionRow->setContentsMargins(0, 0, 0, 0);
    selectionRow->setSpacing(8);
    m_selectionLabel = new QLabel(m_selectionBar);
    m_addToCategoryBtn = new QPushButton(
        QIcon::fromTheme(QStringLiteral("folder-new")), tr("Add to Category..."),
        m_selectionBar);
    m_addToCategoryBtn->setToolTip(
        tr("Add all selected wallpapers to one or more categories"));
    m_deleteSelectedBtn = new QPushButton(
        QIcon::fromTheme(QStringLiteral("edit-delete")), tr("Delete Selected"),
        m_selectionBar);
    selectionRow->addWidget(m_selectionLabel);
    selectionRow->addStretch();
    selectionRow->addWidget(m_addToCategoryBtn);
    selectionRow->addWidget(m_deleteSelectedBtn);
    m_selectionBar->setVisible(false);
    m_rootLayout->addWidget(m_selectionBar);

    // 底部：图片位置(P) 显示方式 + 更改图片时间间隔(N) 轮播（仅桌面壁纸）
    m_optionsBar = new QWidget(this);
    auto *optionsRow = new QHBoxLayout(m_optionsBar);
    optionsRow->setContentsMargins(0, 0, 0, 0);
    optionsRow->setSpacing(8);

    auto *methodLabel = new QLabel(tr("Picture Location (P):"), this);
    m_methodCombo = new QComboBox(this);
    for (const auto &m : kMethods)
        m_methodCombo->addItem(tr(m.label));
    m_methodCombo->setCurrentIndex(int(m_displaySettings->method()));
    m_methodCombo->setToolTip(tr("Desktop background fill mode"));

    auto *intervalLabel = new QLabel(tr("Change Picture Interval (N):"), this);
    m_intervalCombo = new QComboBox(this);
    for (const auto &opt : kIntervals)
        m_intervalCombo->addItem(tr(opt.label),
                                 QString::fromUtf8(opt.value));
    // 初始化选中当前轮播策略
    const QString policy = m_appearance->slideshowPolicy();
    int idx = m_intervalCombo->findData(policy);
    if (idx < 0)
        idx = 0; // 未知策略回落「关闭」
    m_intervalCombo->setCurrentIndex(idx);

    optionsRow->addWidget(methodLabel);
    optionsRow->addWidget(m_methodCombo);
    optionsRow->addSpacing(24);
    optionsRow->addWidget(intervalLabel);
    optionsRow->addWidget(m_intervalCombo);
    optionsRow->addStretch();
    m_rootLayout->addWidget(m_optionsBar);

    // 交互
    connect(m_methodCombo, &QComboBox::activated, this, [this](int index) {
        m_displaySettings->setMethod(WallpaperDisplayMethod(index));
    });
    connect(m_intervalCombo, &QComboBox::activated, this, [this](int index) {
        m_appearance->setSlideshowPolicy(
            m_intervalCombo->itemData(index).toString());
    });
    connect(m_sourceCombo, &QComboBox::activated, this, [this](int) {
        m_sourceFilter = m_sourceCombo->currentData().toString();
        // 切换视图后不可见的选中项不应继续参与删除
        if (m_selectionMode && !m_selectedPaths.isEmpty()) {
            m_selectedPaths.clear();
            updateSelectionUi();
        }
        rebuildGroups();
    });
    connect(m_categoryBtn, &QPushButton::clicked, this,
            &WallpaperPage::showCategoryMenu);
    connect(m_selectBtn, &QPushButton::clicked, this,
            &WallpaperPage::toggleSelectionMode);
    connect(m_addToCategoryBtn, &QPushButton::clicked, this,
            &WallpaperPage::showSelectionCategoryDialog);
    connect(m_deleteSelectedBtn, &QPushButton::clicked, this,
            &WallpaperPage::deleteSelectedWallpapers);
    updateSelectionUi();

    // 浏览：文件夹（加入来源）或单个图片/动态壁纸（立即应用）
    auto *browseMenu = new QMenu(browseBtn);
    browseMenu->addAction(tr("Select Folder (F)..."), this, &WallpaperPage::browseFolder);
    m_browseFileAction = browseMenu->addAction(
        tr("Select Image or Dynamic Wallpaper (P)..."), this, &WallpaperPage::browseWallpaperFile);
    browseBtn->setMenu(browseMenu);

    // 拖拽悬停提示遮罩（对鼠标事件透明，拖拽事件继续落到本页）
    m_dropOverlay = new QLabel(tr("Release to set as wallpaper"), this);
    m_dropOverlay->setAlignment(Qt::AlignCenter);
    // 用 GXDE 主题色（调色板 Highlight）；半透明底色 QSS 的 palette() 表达不了，单独拼
    const QColor accent = palette().color(QPalette::Highlight);
    m_dropOverlay->setStyleSheet(QStringLiteral(
        "QLabel {"
        " background: rgba(%1, %2, %3, 0.15);"
        " border: 2px dashed palette(highlight);"
        " border-radius: 8px;"
        " color: palette(highlight); font-size: 16px; font-weight: 500;"
        "}").arg(accent.red()).arg(accent.green()).arg(accent.blue()));
    m_dropOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_dropOverlay->hide();

    updateTargetUi();
}

void WallpaperPage::updateTargetUi()
{
    const bool lock = isLockTarget();
    m_titleLabel->setText(lock ? tr("Select Lock Screen Background") : tr("Select Desktop Background"));
    updateSubtitleText();
    // 显示方式 / 轮播只作用于桌面壁纸
    m_optionsBar->setVisible(!lock);
    if (m_browseFileAction) {
        m_browseFileAction->setText(lock ? tr("Select Image (P)...")
                                         : tr("Select Image or Dynamic Wallpaper (P)..."));
    }
}

void WallpaperPage::updateSubtitleText()
{
    if (!m_subtitleLabel)
        return;
    if (m_selectionMode) {
        m_subtitleLabel->setText(
            tr("Select custom wallpapers, then add them to categories or delete them."));
    } else if (isLockTarget()) {
        m_subtitleLabel->setText(
            tr("Click an image to set it as your lock screen background."));
    } else {
        m_subtitleLabel->setText(
            tr("Click an image to set it as your desktop background."));
    }
}

void WallpaperPage::setTarget(WallpaperTarget target)
{
    const bool changed = m_target != target;
    m_target = target;
    updateTargetUi();

    if (changed && m_selectionMode)
        setSelectionMode(false);

    if (isLockTarget())
        m_lockWallpapers->fetchCurrent();
    if (changed)
        rebuildGroups();
}

void WallpaperPage::reload()
{
    m_thumbnails->invalidate();
    m_appearance->fetchWallpapers();
    m_dynamicWallpapers->fetchCurrentDynamicWallpaper();
    if (isLockTarget())
        m_lockWallpapers->fetchCurrent();
}

void WallpaperPage::setCurrentWallpaper(const QString &uri)
{
    m_currentUri = uri;
    // 若当前壁纸是生成的纯色 PNG，同步纯色条目高亮（否则清掉旧的纯色高亮）
    m_currentSolidPath = solidColorPathFromGeneratedFile(localPathOf(uri));
    if (!isLockTarget())
        updateHighlight();
}

void WallpaperPage::setCurrentLockWallpaper(const QString &path)
{
    m_currentLockPath = path;
    m_currentSolidPath = solidColorPathFromGeneratedFile(localPathOf(path));
    if (isLockTarget())
        updateHighlight();
}

QString WallpaperPage::currentHighlightPath() const
{
    if (!m_currentDynamicPath.isEmpty())
        return m_currentDynamicPath;
    if (!m_currentSolidPath.isEmpty())
        return m_currentSolidPath;
    if (isLockTarget())
        return m_currentLockPath;
    return QUrl(m_currentUri).isLocalFile() ? QUrl(m_currentUri).toLocalFile()
                                            : m_currentUri;
}

void WallpaperPage::updateHighlight()
{
    const QString currentPath = currentHighlightPath();
    for (GroupSection *group : m_groups) {
        const auto items = group->findChildren<ThumbnailItem *>();
        for (ThumbnailItem *item : items)
            item->setCurrent(!currentPath.isEmpty() && item->path() == currentPath);
    }
}

void WallpaperPage::populateSources()
{
    const QString previous = m_sourceFilter;
    m_sourceCombo->clear();
    m_sourceCombo->addItem(tr("All Wallpapers"), QString());
    m_sourceCombo->addItem(tr("System Wallpapers"), QStringLiteral("system"));
    m_sourceCombo->addItem(tr("Custom Wallpapers"), QStringLiteral("custom"));

    // 用户自定义分类（不是来源目录，而是壁纸的虚拟归类）
    const QStringList categoryNames = m_categories->names();
    if (!categoryNames.isEmpty()) {
        m_sourceCombo->insertSeparator(m_sourceCombo->count());
        for (const QString &name : categoryNames) {
            m_sourceCombo->addItem(tr("Category: %1").arg(name),
                                   QStringLiteral("category:") + name);
        }
    }

    // 浏览添加过的目录来源
    QStringList dirKeys;
    for (const auto &e : m_entries) {
        if (e.sourceKey.startsWith(QLatin1String("dir:"))
            && !dirKeys.contains(e.sourceKey))
            dirKeys << e.sourceKey;
    }
    dirKeys.sort();
    if (!dirKeys.isEmpty())
        m_sourceCombo->insertSeparator(m_sourceCombo->count());
    for (const QString &key : dirKeys)
        m_sourceCombo->addItem(QDir(key.mid(4)).dirName(), key);

    int idx = m_sourceCombo->findData(previous);
    if (idx < 0)
        idx = 0;
    m_sourceCombo->setCurrentIndex(idx);
    m_sourceFilter = m_sourceCombo->itemData(idx).toString();
}

void WallpaperPage::rebuildGroups()
{
    // 拆旧（先从布局摘除，避免连续重建时旧分组残留、撑高滚动区）
    for (GroupSection *group : m_groups) {
        m_scrollLayout->removeWidget(group);
        group->hide();
        group->deleteLater();
    }
    m_groups.clear();

    struct GroupData {
        QString title;
        QList<WallpaperEntry> entries;
    };
    QList<GroupData> groups;

    const auto appendGroup = [&groups](const QString &title,
                                       const QList<WallpaperEntry> &entries) {
        if (!entries.isEmpty())
            groups.append({title, entries});
    };
    const auto targetAccepts = [this](const WallpaperEntry &entry) {
        return !(isLockTarget() && entry.isVideo);
    };

    const bool categoryFilter =
        m_sourceFilter.startsWith(QLatin1String("category:"));
    static const QString categoryPrefix = QStringLiteral("category:");
    const QString categoryName =
        categoryFilter ? m_sourceFilter.mid(categoryPrefix.size()) : QString();

    if (categoryFilter) {
        QList<WallpaperEntry> entries;
        for (const auto &entry : m_entries) {
            if (targetAccepts(entry)
                    && m_categories->inCategory(categoryName, entry.path))
                entries << entry;
        }
        appendGroup(categoryName, entries);
    } else {
        // 「全部壁纸」中把用户分类作为置顶分组；来源过滤时保持原有分组，
        // 避免同一张壁纸在过滤视图里重复出现。
        if (m_sourceFilter.isEmpty()) {
            for (const QString &name : m_categories->names()) {
                QList<WallpaperEntry> entries;
                for (const auto &entry : m_entries) {
                    if (targetAccepts(entry)
                            && m_categories->inCategory(name, entry.path))
                        entries << entry;
                }
                appendGroup(tr("Category: %1").arg(name), entries);
            }
        }

        // 按首次出现顺序聚类（daemon 返回顺序：自定义壁纸在前）
        QList<QPair<QString, QList<WallpaperEntry>>> normalGroups;
        for (const auto &entry : m_entries) {
            if (!targetAccepts(entry))
                continue;
            if (!m_sourceFilter.isEmpty() && entry.sourceKey != m_sourceFilter)
                continue;

            bool found = false;
            for (auto &group : normalGroups) {
                if (group.first == entry.group) {
                    group.second << entry;
                    found = true;
                    break;
                }
            }
            if (!found)
                normalGroups.append({entry.group, QList<WallpaperEntry>{entry}});
        }
        for (const auto &group : normalGroups)
            appendGroup(groupDisplayName(group.first), group.second);

        // 纯色壁纸分组：仅「全部壁纸」视图，置于自定义/系统壁纸之后
        if (m_sourceFilter.isEmpty())
            appendGroup(tr("Solid Color Wallpapers"), buildSolidEntries());
    }

    const QString currentPath = currentHighlightPath();
    QSet<QString> requested;
    QStringList pathsToLoad;

    int insertPos = 0;
    for (const GroupData &group : groups) {
        auto *section = new GroupSection(group.title, group.entries.size(),
                                         m_scrollContent);
        // 连接放循环外：每组只连一次，避免每张卡重复触发
        connect(section, &GroupSection::itemClicked, this,
                &WallpaperPage::applyWallpaper);
        connect(section, &GroupSection::itemHovered, this,
                [this](const QString &path) {
                    if (isSolidColorPath(path))
                        return; // 纯色缩略图已内联，无需异步请求
                    m_thumbnails->request(path, QSize(156, 96));
                });
        for (const auto &entry : group.entries) {
            auto *item = new ThumbnailItem(entry.path, section);
            item->setCurrent(entry.path == currentPath);
            item->setVideo(entry.isVideo);
            item->setSelectable(canDeleteWallpaper(entry.path));
            item->setChecked(m_selectedPaths.contains(entry.path));
            item->setSelectionMode(m_selectionMode);
            connect(item, &ThumbnailItem::selectionToggled, this,
                    &WallpaperPage::onItemSelectionToggled);

            if (isSolidColorPath(entry.path)) {
                // 纯色条目：缩略图内联生成，不入分类、不请求缩略图
                if (isCustomColorPath(entry.path)) {
                    item->setToolTip(tr("Custom Color…"));
                    item->setPixmap(customColorThumbnail(QSize(156, 96)));
                } else {
                    const QColor color = solidColorOf(entry.path);
                    item->setToolTip(
                        tr("Solid Color: %1").arg(color.name(QColor::HexRgb).toUpper()));
                    item->setPixmap(solidColorThumbnail(color, QSize(156, 96)));
                }
                connect(item, &ThumbnailItem::contextMenuRequested, this,
                        &WallpaperPage::showSolidContextMenu);
                section->addItem(item);
                continue;
            }

            item->setToolTip(tr("%1\nRight-click to add to a category").arg(entry.path));
            connect(item, &ThumbnailItem::contextMenuRequested, this,
                    &WallpaperPage::showItemContextMenu);
            section->addItem(item);
            if (!requested.contains(entry.path)) {
                requested << entry.path;
                pathsToLoad << entry.path;
            }
        }
        m_groups << section;
        m_scrollLayout->insertWidget(insertPos++, section);
    }

    // 关键：缩略图请求必须在分组加入 m_groups 之后。
    // 缓存命中时 request() 会同步发 thumbnailReady，而 onThumbnailReady
    // 只能遍历 m_groups 找到卡片；若在注册前请求，首屏缩略图会丢失，
    // 直到鼠标悬停再次触发请求才显示。
    for (const QString &path : pathsToLoad)
        m_thumbnails->request(path, QSize(156, 96));

    // 重建后只保留仍可见的选中项：切换来源或批量移出当前分类后，
    // 不可见的卡片不应继续参与批量归类/删除
    if (m_selectionMode) {
        QSet<QString> visible;
        for (GroupSection *group : m_groups) {
            const auto items = group->findChildren<ThumbnailItem *>();
            for (ThumbnailItem *item : items)
                visible.insert(item->path());
        }
        QSet<QString> kept;
        for (const QString &path : m_selectedPaths) {
            if (visible.contains(path))
                kept.insert(path);
        }
        if (kept != m_selectedPaths) {
            m_selectedPaths = kept;
            updateSelectionUi();
        }
    }
}

void WallpaperPage::onThumbnailReady(const QString &path, const QPixmap &pixmap)
{
    for (GroupSection *group : m_groups) {
        const auto items = group->findChildren<ThumbnailItem *>();
        for (ThumbnailItem *item : items) {
            if (item->path() == path)
                item->setPixmap(pixmap);
        }
    }
}

void WallpaperPage::applyWallpaper(const QString &path)
{
    if (m_selectionMode)
        return; // 多选模式下点击只勾选，不应用壁纸

    // 纯色壁纸：把虚拟路径 solidcolor:… 转成真实纯色 PNG，再走静态应用流程
    QString realPath = path;
    if (isSolidColorPath(path)) {
        QColor color;
        if (isCustomColorPath(path)) {
            color = pickCustomColor();
            if (!color.isValid())
                return; // 用户在选色框取消
            if (!m_customSolidColors.contains(color)) {
                m_customSolidColors << color;
                if (m_customSolidColors.size() > 16)
                    m_customSolidColors.removeFirst();
                saveCustomSolidColors();
            }
            rebuildGroups(); // 让新选颜色出现在纯色分组并高亮
        } else {
            color = solidColorOf(path);
        }
        realPath = generateSolidColorWallpaper(color);
        if (realPath.isEmpty()) {
            showWarning(this, tr("Cannot set solid color wallpaper"),
                        tr("Failed to generate solid color wallpaper."));
            return;
        }
        m_currentSolidPath = solidColorEntryPath(color);
        m_currentDynamicPath.clear(); // 纯色为静态，停用视频动态壁纸
    } else {
        m_currentSolidPath.clear();
    }

    if (isLockTarget()) {
        if (isVideoFile(realPath)) {
            showWarning(this, tr("Cannot set lock screen wallpaper"),
                        tr("Lock screen wallpaper only supports static images, not dynamic wallpapers."));
            return;
        }
        // 乐观高亮；失败时 PickerWidget 会回读 gxdm 的真实状态
        m_currentLockPath = realPath;
        updateHighlight();
        m_lockWallpapers->applyLockWallpaper(realPath);
        return;
    }

    // 视频条目 → 视频动态壁纸（走桌面面板 DBus，图片位置(P) 显示方式等
    // 静态壁纸选项对它不适用）；面板侧同样会停用正在播放的其它静态配置
    if (isVideoFile(realPath)) {
        m_currentUri.clear();
        m_currentDynamicPath = realPath; // 乐观高亮
        updateHighlight();
        m_dynamicWallpapers->applyDynamicWallpaper(realPath);
        emit dynamicWallpaperApplied(realPath);
        return;
    }

    // 静态壁纸与动态壁纸互斥：真实会话上 daemon 联动 backgroundUris 后
    // 面板会自动停用动态壁纸，但 daemon 缺席的栈上不会——显式停用一次
    // 保证行为一致（面板对空调用幂等，重复停用无害）
    if (!m_currentDynamicPath.isEmpty()) {
        m_currentDynamicPath.clear();
        m_dynamicWallpapers->applyDynamicWallpaper(QString());
    }

    const QString uri = QUrl::fromLocalFile(realPath).toString();
    m_appearance->applyWallpaper(uri);
    // 乐观高亮；失败信号到达时 PickerWidget 会刷新真实状态
    m_currentUri = uri;
    updateHighlight();
    emit wallpaperApplied(uri);
}

// ---------------------------------------------------------------------------
// 纯色壁纸
// ---------------------------------------------------------------------------

static QString customSolidColorsPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/GXDE/gxde-wallpaper-chooser/solid-colors.json");
}

QList<WallpaperEntry> WallpaperPage::buildSolidEntries() const
{
    QList<WallpaperEntry> entries;
    for (const QColor &c : solidPalette())
        entries << makeSolidEntry(c);
    for (const QColor &c : m_customSolidColors)
        entries << makeSolidEntry(c);
    entries << makeSolidEntry(QColor(), true); // 自定义颜色入口
    return entries;
}

void WallpaperPage::loadCustomSolidColors()
{
    m_customSolidColors.clear();
    QFile file(customSolidColorsPath());
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isArray())
        return;
    for (const QJsonValue &v : doc.array()) {
        const QColor c(v.toString());
        if (c.isValid())
            m_customSolidColors << c;
    }
}

void WallpaperPage::saveCustomSolidColors()
{
    const QString path = customSolidColorsPath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return;
    QJsonArray arr;
    for (const QColor &c : m_customSolidColors)
        arr.append(c.name(QColor::HexRgb));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    file.commit();
}

QColor WallpaperPage::pickCustomColor()
{
    const QColor initial = m_customSolidColors.isEmpty()
        ? QColor(255, 255, 255)
        : m_customSolidColors.last();
    return QColorDialog::getColor(initial, this, tr("Select Solid Color"));
}

void WallpaperPage::showSolidContextMenu(const QString &path,
                                         const QPoint &globalPos)
{
    if (m_selectionMode)
        return; // 多选模式下右键菜单不参与
    if (isCustomColorPath(path))
        return; // 自定义颜色入口不提供右键菜单
    const QColor color = solidColorOf(path);
    if (!m_customSolidColors.contains(color))
        return; // 内置预设色不提供右键菜单

    QMenu menu(this);
    menu.addAction(tr("Delete this color"), this, [this, color] {
        m_customSolidColors.removeAll(color);
        if (m_currentSolidPath == solidColorEntryPath(color))
            m_currentSolidPath.clear();
        saveCustomSolidColors();
        rebuildGroups();
    });
    menu.exec(globalPos);
}

void WallpaperPage::browseFolder()
{
    Dtk::Widget::DFileDialog dialog(
        this, tr("Select Picture Location"), QStringLiteral("/usr/share/wallpapers"));
    dialog.setFileMode(QFileDialog::Directory);
    dialog.setOption(QFileDialog::ShowDirsOnly, true);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString dir = dialog.selectedFiles().value(0);
    if (dir.isEmpty())
        return;
    addDirectorySource(dir);
}

void WallpaperPage::browseWallpaperFile()
{
    const QStringList images = imageNameFilters();
    const QStringList videos = videoNameFilters();
    const QString pictures =
        QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);

    QStringList nameFilters;
    if (isLockTarget()) {
        nameFilters << tr("Images (%1)").arg(images.join(QLatin1Char(' ')))
                    << tr("All Files (*)");
    } else {
        nameFilters << tr("Images and Dynamic Wallpapers (%1)")
                           .arg((images + videos).join(QLatin1Char(' ')))
                    << tr("Images (%1)").arg(images.join(QLatin1Char(' ')))
                    << tr("Dynamic Wallpapers (%1)").arg(videos.join(QLatin1Char(' ')))
                    << tr("All Files (*)");
    }

    Dtk::Widget::DFileDialog dialog(
        this, isLockTarget() ? tr("Select Lock Screen Image") : tr("Select Image or Dynamic Wallpaper"),
        pictures.isEmpty() ? QDir::homePath() : pictures);
    dialog.setFileMode(QFileDialog::ExistingFile);
    dialog.setAcceptMode(QFileDialog::AcceptOpen);
    dialog.setNameFilters(nameFilters);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString file = dialog.selectedFiles().value(0);
    if (file.isEmpty())
        return;
    applyExternalWallpaper(file);
}

void WallpaperPage::addDirectorySource(const QString &dir)
{
    const QString key = QStringLiteral("dir:") + dir;
    const auto scanned = scanDirectory(dir);
    if (scanned.isEmpty())
        return;
    m_entries = mergeEntries(m_entries, scanned);
    m_sourceFilter = key;
    populateSources();
    rebuildGroups();
}

void WallpaperPage::applyExternalWallpaper(const QString &pathOrUrl)
{
    QString path = localPathOf(pathOrUrl);
    if (path.isEmpty() || !QFileInfo::exists(path))
        return;
    if (!isSupportedWallpaperFile(path)) {
        showWarning(this, tr("Cannot set wallpaper"),
                    tr("The file %1 is not a valid image or dynamic wallpaper.").arg(path));
        return;
    }
    if (isLockTarget() && isVideoFile(path)) {
        showWarning(this, tr("Cannot set lock screen wallpaper"),
                    tr("Lock screen wallpaper only supports static images, not dynamic wallpapers."));
        return;
    }

    // 图片拷入自定义壁纸库（与 daemon 应用时 Prepare 入库的契约一致，
    // 重新加载后仍出现在「自定义壁纸」；视频由桌面面板入库，条目记原始路径）
    if (!isVideoFile(path)) {
        const QString persisted = persistWallpaperToLibrary(path);
        if (QFileInfo::exists(persisted))
            path = persisted;
    }

    const WallpaperEntry entry = entryForFile(path);
    bool exists = false;
    for (const auto &e : m_entries) {
        if (e.path == entry.path) {
            exists = true;
            break;
        }
    }
    if (!exists)
        m_entries = mergeEntries(m_entries, QList<WallpaperEntry>{entry});

    // 来源切到新条目所在分组，应用后卡片可见、高亮
    m_sourceFilter = entry.sourceKey;
    populateSources();
    rebuildGroups();

    applyWallpaper(path);
}

QString WallpaperPage::firstDroppablePath(const QList<QUrl> &urls) const
{
    for (const QUrl &url : urls) {
        if (!url.isLocalFile())
            continue;
        const QString path = url.toLocalFile();
        if (QFileInfo(path).isDir())
            return path;
        if (isLockTarget() ? isImageFile(path) : isSupportedWallpaperFile(path))
            return path;
    }
    return QString();
}

void WallpaperPage::dragEnterEvent(QDragEnterEvent *event)
{
    if (firstDroppablePath(event->mimeData()->urls()).isEmpty())
        return; // 维持 ignore：光标显示禁止放置
    event->acceptProposedAction();
    showDropOverlay();
}

void WallpaperPage::dragMoveEvent(QDragMoveEvent *event)
{
    if (!firstDroppablePath(event->mimeData()->urls()).isEmpty())
        event->acceptProposedAction();
}

void WallpaperPage::dragLeaveEvent(QDragLeaveEvent *event)
{
    Q_UNUSED(event);
    m_dropOverlay->hide();
}

void WallpaperPage::dropEvent(QDropEvent *event)
{
    m_dropOverlay->hide();
    const QString path = firstDroppablePath(event->mimeData()->urls());
    if (path.isEmpty())
        return;
    event->acceptProposedAction();

    if (QFileInfo(path).isDir())
        addDirectorySource(path); // 文件夹：等同「浏览文件夹」
    else
        applyExternalWallpaper(path);
}

void WallpaperPage::showDropOverlay()
{
    m_dropOverlay->setGeometry(rect());
    m_dropOverlay->raise();
    m_dropOverlay->show();
}

// ---------------------------------------------------------------------------
// 用户自定义分类
// ---------------------------------------------------------------------------

QString WallpaperPage::promptCategoryName(const QString &title,
                                          const QString &initial)
{
    bool ok = false;
    const QString name = Dtk::Widget::DInputDialog::getText(
        this, title, tr("Category Name:"), QLineEdit::Normal, initial, &ok).trimmed();
    if (!ok || name.isEmpty())
        return QString();
    if (m_categories->contains(name) && name != initial) {
        showWarning(this, tr("Category already exists"),
                    tr("A category named %1 already exists.").arg(name));
        return QString();
    }
    return name;
}

void WallpaperPage::createCategoryInteractive()
{
    const QString name = promptCategoryName(tr("New Category"));
    if (name.isEmpty())
        return;
    if (!m_categories->create(name)) {
        showWarning(this, tr("Cannot create category"),
                    tr("Failed to create category %1.").arg(name));
        return;
    }
    refreshCategories();
    QToolTip::showText(
        m_categoryBtn->mapToGlobal(QPoint(m_categoryBtn->width() / 2,
                                          m_categoryBtn->height())),
        tr("Created category %1; right-click any wallpaper to add it.").arg(name),
        m_categoryBtn, QRect(), 4000);
}

void WallpaperPage::createCategoryForPath(const QString &path)
{
    const QString name = promptCategoryName(tr("New Category"));
    if (name.isEmpty())
        return;
    if (!m_categories->create(name)
            || !m_categories->assign(name, path)) {
        showWarning(this, tr("Cannot create category"),
                    tr("Failed to create category %1.").arg(name));
        return;
    }
    refreshCategories();
}

void WallpaperPage::renameCategoryInteractive(const QString &name)
{
    const QString newName = promptCategoryName(tr("Rename Category"), name);
    if (newName.isEmpty() || newName == name)
        return;
    if (!m_categories->rename(name, newName)) {
        showWarning(this, tr("Cannot rename category"),
                    tr("Failed to rename category %1.").arg(name));
        return;
    }
    if (m_sourceFilter == QStringLiteral("category:") + name)
        m_sourceFilter = QStringLiteral("category:") + newName;
    refreshCategories();
}

void WallpaperPage::deleteCategoryInteractive(const QString &name)
{
    if (!askConfirm(this, tr("Delete Category"),
                    tr("Delete category %1? Wallpaper files will not be removed.").arg(name),
                    tr("Delete")))
        return;
    if (!m_categories->remove(name)) {
        showWarning(this, tr("Cannot delete category"),
                    tr("Failed to delete category %1.").arg(name));
        return;
    }
    if (m_sourceFilter == QStringLiteral("category:") + name)
        m_sourceFilter.clear();
    refreshCategories();
}

void WallpaperPage::refreshCategories()
{
    populateSources();
    rebuildGroups();
}

void WallpaperPage::showCategoryMenu()
{
    QMenu menu(this);
    menu.addAction(tr("New Category (N)..."), this,
                   &WallpaperPage::createCategoryInteractive);

    const QStringList names = m_categories->names();
    if (names.isEmpty()) {
        menu.addSeparator();
        QAction *hint = menu.addAction(tr("After creating a category, right-click a wallpaper to add it"));
        hint->setEnabled(false);
    } else {
        menu.addSeparator();
        for (const QString &name : names) {
            QMenu *sub = menu.addMenu(menuText(name));
            sub->addAction(tr("View this category"), this, [this, name] {
                m_sourceFilter = QStringLiteral("category:") + name;
                const int idx = m_sourceCombo->findData(m_sourceFilter);
                if (idx >= 0)
                    m_sourceCombo->setCurrentIndex(idx);
                rebuildGroups();
            });
            sub->addAction(tr("Rename..."), this,
                           [this, name] { renameCategoryInteractive(name); });
            sub->addAction(tr("Delete Category"), this,
                           [this, name] { deleteCategoryInteractive(name); });
        }
    }

    menu.exec(m_categoryBtn->mapToGlobal(
        QPoint(0, m_categoryBtn->height())));
}

void WallpaperPage::showItemContextMenu(const QString &path,
                                        const QPoint &globalPos)
{
    if (m_selectionMode)
        return; // 多选模式下右键菜单不参与
    QMenu menu(this);
    QMenu *assignMenu = menu.addMenu(tr("Add to Category"));

    const QStringList names = m_categories->names();
    const QStringList assigned = m_categories->categoriesFor(path);

    if (names.isEmpty()) {
        QAction *hint = assignMenu->addAction(tr("No categories yet; create one first"));
        hint->setEnabled(false);
    } else {
        for (const QString &name : names) {
            QAction *action = assignMenu->addAction(menuText(name));
            action->setCheckable(true);
            action->setChecked(assigned.contains(name));
            connect(action, &QAction::toggled, this,
                    [this, name, path](bool checked) {
                        if (checked)
                            m_categories->assign(name, path);
                        else
                            m_categories->unassign(name, path);
                        refreshCategories();
                    });
        }
    }
    assignMenu->addSeparator();
    assignMenu->addAction(tr("New Category and Add..."), this,
                          [this, path] { createCategoryForPath(path); });

    if (!assigned.isEmpty()) {
        menu.addAction(tr("Remove from All Categories"), this, [this, path, assigned] {
            for (const QString &name : assigned)
                m_categories->unassign(name, path);
            refreshCategories();
        });
    }

    menu.addSeparator();
    menu.addAction(isLockTarget() ? tr("Set as Lock Screen Wallpaper") : tr("Set as Desktop Wallpaper"),
                   this, [this, path] { applyWallpaper(path); });

    if (canDeleteWallpaper(path)) {
        menu.addAction(QIcon::fromTheme(QStringLiteral("edit-delete")),
                       tr("Delete"), this, [this, path] {
                           deleteWallpaper(path);
                       });
    }

    menu.exec(globalPos);
}

bool WallpaperPage::canDeleteWallpaper(const QString &path) const
{
    for (const WallpaperEntry &entry : m_entries) {
        if (entry.path == path)
            return entry.deletable
                || entry.sourceKey == QLatin1String("custom");
    }
    return false;
}

// ---------------------------------------------------------------------------
// 多选删除
// ---------------------------------------------------------------------------

void WallpaperPage::setSelectionMode(bool on)
{
    if (m_selectionMode == on)
        return;
    m_selectionMode = on;
    m_selectedPaths.clear();

    if (m_selectBtn) {
        m_selectBtn->setChecked(on);
        m_selectBtn->setText(on ? tr("Cancel Multi-select") : tr("Multi-select"));
    }
    if (m_selectionBar) {
        m_selectionBar->setVisible(on);
        // 立即重排：滚动区尺寸提示依赖内容，延迟布局会让操作栏暂时压在
        // 滚动区上，按钮点不到，反而点到底下的分组标题
        m_rootLayout->invalidate();
        m_rootLayout->activate();
    }
    updateSubtitleText();

    for (GroupSection *group : m_groups) {
        const auto items = group->findChildren<ThumbnailItem *>();
        for (ThumbnailItem *item : items) {
            item->setChecked(false);
            item->setSelectionMode(on);
        }
    }
    updateSelectionUi();
}

void WallpaperPage::onItemSelectionToggled(const QString &path, bool checked)
{
    if (!m_selectionMode || !canDeleteWallpaper(path))
        return;
    // 同一张壁纸可能同时出现在分类分组和原分组，同步所有卡片的勾选态
    for (GroupSection *group : m_groups) {
        const auto items = group->findChildren<ThumbnailItem *>();
        for (ThumbnailItem *item : items) {
            if (item->path() == path)
                item->setChecked(checked);
        }
    }
    if (checked)
        m_selectedPaths.insert(path);
    else
        m_selectedPaths.remove(path);
    updateSelectionUi();
}

void WallpaperPage::updateSelectionUi()
{
    const int count = m_selectedPaths.size();
    if (m_selectionLabel)
        m_selectionLabel->setText(tr("Selected: %1").arg(count));
    if (m_addToCategoryBtn)
        m_addToCategoryBtn->setEnabled(count > 0);
    if (m_deleteSelectedBtn)
        m_deleteSelectedBtn->setEnabled(count > 0);
}

void WallpaperPage::showSelectionCategoryDialog()
{
    if (!m_selectionMode || m_selectedPaths.isEmpty())
        return;

    // 还没有任何分类时，直接走「新建分类并全部加入」，少一次空对话框
    const QStringList names = m_categories->names();
    if (names.isEmpty()) {
        createCategoryForSelected();
        return;
    }

    const QStringList selectedPaths(m_selectedPaths.begin(), m_selectedPaths.end());
    const int selectedCount = selectedPaths.size();

    Dtk::Widget::DDialog dialog(
        tr("Add to Categories"),
        tr("Choose the categories for the %1 selected wallpaper(s). "
           "Partially checked categories contain only some of them.")
            .arg(selectedCount),
        this);
    dialog.setIcon(QIcon::fromTheme(QStringLiteral("folder")), QSize(32, 32));

    auto *content = new QWidget;
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);

    auto *scroll = new QScrollArea(content);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumWidth(280);
    // 分类较多时限制高度并滚动，避免对话框超出屏幕
    scroll->setMaximumHeight(qMin(300, 34 * names.size() + 8));

    auto *listHost = new QWidget;
    auto *listLayout = new QVBoxLayout(listHost);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(6);

    struct Choice {
        QString name;
        CategoryCheckBox *box;
    };
    QList<Choice> choices;
    for (const QString &name : names) {
        int assigned = 0;
        for (const QString &path : selectedPaths) {
            if (m_categories->inCategory(name, path))
                ++assigned;
        }
        auto *box = new CategoryCheckBox(name, listHost);
        box->setTristate(true); // 只用于显示「部分已归类」，点击不循环到该态
        box->setCheckState(assigned == selectedCount ? Qt::Checked
                           : assigned > 0        ? Qt::PartiallyChecked
                                                 : Qt::Unchecked);
        listLayout->addWidget(box);
        choices.append({name, box});
    }
    listLayout->addStretch();
    scroll->setWidget(listHost);
    contentLayout->addWidget(scroll);
    dialog.addContent(content);

    dialog.addButton(tr("Cancel"));
    const int newCategoryButton = dialog.addButton(tr("New Category and Add..."));
    const int applyButton =
        dialog.addButton(tr("Apply"), true, Dtk::Widget::DDialog::ButtonRecommend);

    const int clicked = dialog.exec();
    if (clicked == newCategoryButton) {
        createCategoryForSelected();
        return;
    }
    if (clicked != applyButton)
        return;

    int failed = 0;
    for (const Choice &choice : choices) {
        const Qt::CheckState state = choice.box->checkState();
        if (state == Qt::PartiallyChecked)
            continue; // 未改动的「部分归类」保持原样
        for (const QString &path : selectedPaths) {
            const bool ok = state == Qt::Checked
                ? m_categories->assign(choice.name, path)
                : m_categories->unassign(choice.name, path);
            if (!ok)
                ++failed;
        }
    }

    refreshCategories();
    if (failed > 0) {
        showWarning(this, tr("Cannot update categories"),
                    tr("Failed to update the category assignment of %1 wallpaper(s).")
                        .arg(failed));
        return;
    }
    QToolTip::showText(
        m_addToCategoryBtn->mapToGlobal(
            QPoint(m_addToCategoryBtn->width() / 2, m_addToCategoryBtn->height())),
        tr("Categories updated for %1 selected wallpaper(s).").arg(selectedCount),
        m_addToCategoryBtn, QRect(), 4000);
}

void WallpaperPage::createCategoryForSelected()
{
    if (!m_selectionMode || m_selectedPaths.isEmpty())
        return;

    const QString name = promptCategoryName(tr("New Category"));
    if (name.isEmpty())
        return;
    if (!m_categories->create(name)) {
        showWarning(this, tr("Cannot create category"),
                    tr("Failed to create category %1.").arg(name));
        return;
    }

    const QStringList selectedPaths(m_selectedPaths.begin(), m_selectedPaths.end());
    int failed = 0;
    for (const QString &path : selectedPaths) {
        if (!m_categories->assign(name, path))
            ++failed;
    }
    refreshCategories();

    if (failed > 0) {
        showWarning(this, tr("Cannot update categories"),
                    tr("Failed to add %1 selected wallpaper(s) to category %2.")
                        .arg(failed).arg(name));
        return;
    }
    QToolTip::showText(
        m_addToCategoryBtn->mapToGlobal(
            QPoint(m_addToCategoryBtn->width() / 2, m_addToCategoryBtn->height())),
        tr("Added %1 selected wallpaper(s) to category %2.")
            .arg(selectedPaths.size()).arg(name),
        m_addToCategoryBtn, QRect(), 4000);
}

void WallpaperPage::deleteSelectedWallpapers()
{
    if (!m_selectionMode || m_selectedPaths.isEmpty())
        return;

    const QStringList paths(m_selectedPaths.begin(), m_selectedPaths.end());
    if (!askConfirm(this, tr("Delete Wallpapers"),
                    tr("Delete %1 selected wallpaper(s)? The image files will be removed from disk.")
                        .arg(paths.size()),
                    tr("Delete")))
        return;

    QStringList failed;
    for (const QString &path : paths) {
        if (!canDeleteWallpaper(path))
            continue;
        if (!removeWallpaperFile(path))
            failed << QFileInfo(path).fileName();
    }

    setSelectionMode(false);
    populateSources();
    rebuildGroups();

    if (!failed.isEmpty()) {
        showWarning(this, tr("Cannot delete wallpaper"),
                    tr("Failed to delete %1.")
                        .arg(failed.join(QStringLiteral(", "))));
    }
}

bool WallpaperPage::removeWallpaperFile(const QString &path)
{
    if (!canDeleteWallpaper(path))
        return false;

    const QString localPath = localPathOf(path);
    if (QFileInfo::exists(localPath) && !QFile::remove(localPath))
        return false;

    // 分类只保存路径，同步清掉已删除文件的归属，避免分类里残留空条目
    for (const QString &name : m_categories->categoriesFor(path))
        m_categories->unassign(name, path);

    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).path == path) {
            m_entries.removeAt(i);
            break;
        }
    }
    return true;
}

void WallpaperPage::deleteWallpaper(const QString &path)
{
    if (!canDeleteWallpaper(path))
        return;

    if (!askConfirm(this, tr("Delete Wallpaper"),
                    tr("Delete wallpaper %1? The image file will be removed from disk.")
                        .arg(QFileInfo(path).fileName()),
                    tr("Delete")))
        return;

    if (!removeWallpaperFile(path)) {
        showWarning(this, tr("Cannot delete wallpaper"),
                    tr("Failed to delete %1.").arg(localPathOf(path)));
        return;
    }

    populateSources();
    rebuildGroups();
}

void WallpaperPage::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && m_selectionMode) {
        setSelectionMode(false);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace GxdeWallpaper
