# gxde-wallpaper-chooser

GXDE 壁纸与屏保选择器——旧 `gxde-wallpaper-chooser-wayland`（`gxde-file-manager/gxde-wallpaper-chooser`）的重写，
窗口布局参照 Windows 7「选择桌面背景」设计稿。

技术栈：Qt6 + [dtk2widget-qt6](https://gitee.com/GXDE-OS/dtk2widget-qt6)。

## 组件与版本要求

高级壁纸轮播已从 deepin-daemon 内建模块迁出，由以下组件协作，版本需配套：

| 组件 | 版本 | 职责 |
|---|---|---|
| `gxde-wallpaper-chooser` | 0.2.15+ | 本仓库。壁纸/锁屏/屏保 UI；写入 `slideshow.json`、`categories.json`、`folders.json` 与 gsettings 轮播间隔；手动设置壁纸。**不负责轮播调度**。 |
| `gxde-daemon` | 1.3.26+ | 提供 `wallpaper-slideshow` 插件（manifest：`manifests/wallpaper-slideshow.json`，可执行文件：`/usr/libexec/gxde-daemon/wallpaper-slideshow/gxde-wallpaper-slideshow`），由 `gxde-daemon-manager` 在登录会话监督启动，不占用 D-Bus 名。读取 chooser 配置并调度图片/视频轮播；1.3.26+ 支持锁屏跟随桌面背景（图片和视频）。 |
| `gxde-desktop-panel` | 6.4.39+ | 桌面面板。提供非持久化 `SetWallpaperTransient` / `SetDynamicWallpaperTransient`（轮播优先调用，只引用原文件、**不拷贝入库**）与持久化 `SetWallpaper` / `SetDynamicWallpaper`（手动设置/旧版回退，会入库）。面板负责实际应用、持久化与桌面刷新。 |
| `deepin-daemon` | 4.0.22+ | 只保留薄壁纸切换 API：`com.deepin.daemon.Appearance.Set("background", ...)`，以及 GXDE Wayland（flakewm）下 `com.deepin.wm` 调用失败时回退写 `com.deepin.dde.appearance background-uris[0]`；保留 `WallpaperSlideShow` 设置同步。**不再内置轮播调度**（4.0.21 及更早仍带内建调度，需升级到 4.0.22+ 避免与插件重复调度）。 |
| `gsettings` schema | `com.deepin.dde.appearance` | 保存轮播间隔策略 `wallpaper-slideshow` 与当前背景 `background-uris[0]`；插件监听前者，面板/回退路径更新后者。 |

简言之：**chooser 写配置，gxde-daemon 插件做调度，桌面面板做应用/刷新，deepin-daemon 提供切换 API 与 Wayland 回退。**

打包/依赖建议：`gxde-desktop-panel >= 6.4.39`、`gxde-daemon >= 1.3.26`、
`deepin-daemon >= 4.0.22`；版本不配套时见「已知限制」中的回退行为。

## 构建

```bash
sudo apt install cmake qt6-base-dev libdtk2widget6-dev libgsettings-qt6-dev
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/src/gxde-wallpaper-chooser
```

## 翻译

界面文案的英文原文写在 `tr()` / `QT_TRANSLATE_NOOP()` 里（运行期用 `tr(变量)`
取显示名的选项表必须用 `QT_TRANSLATE_NOOP` 标注，否则 `lupdate` 提取不到），
中文译文在 `translations/gxde-wallpaper-chooser_zh_CN.ts`：

```bash
# 提取源码里的新文案（保留已有译文，顺带清理失效条目）
lupdate src -ts translations/gxde-wallpaper-chooser_zh_CN.ts -no-obsolete
# 填写 .ts 中 type="unfinished" 的条目后，编译出 .qm
lrelease translations/gxde-wallpaper-chooser_zh_CN.ts \
         -qm translations/gxde-wallpaper-chooser_zh_CN.qm
```

构建时 CMake 会从 `.ts` 重新生成 `.qm` 并安装到
`share/gxde-wallpaper-chooser/translations/`；没有 `lrelease` 的构建环境
直接安装仓库内提交的 `.qm`。

## 产物

| 产物 | 说明 |
|---|---|
| `build/src/gxde-wallpaper-chooser` | 独立窗口（桌面右键「壁纸与屏保」入口 / 直接启动） |
| `build/src/libgxde-wallpicker.a` | 可嵌入控件库，供控制中心复用 |

## 配置契约（chooser 写，轮播插件读）

配置目录：`$XDG_CONFIG_HOME/GXDE/gxde-wallpaper-chooser/`（默认 `~/.config/GXDE/gxde-wallpaper-chooser/`）。

### `slideshow.json`：轮播来源、播放顺序与锁屏跟随桌面背景

```json
{
  "version": 1,
  "source": "all",
  "order": "random",
  "lockFollow": false
}
```

- `source`：`all` / `system` / `custom` / `category:<name>` / `dir:<abs-path>`；默认 `all`。
- `order`：`random` / `sequential` / `reverse`；默认 `random`。
- `lockFollow`：`true` = 锁屏跟随当前桌面背景（手动设置或轮播中的图片/视频）；`false` = 保持手动锁屏；默认 `false`。
- 缺省或非法值回退默认（`all` / `random` / `false`）。
- UI 映射：顶部「图片位置」来源下拉的「全部壁纸」data 为 `""`，写入配置时映射为 `"all"`；
  其它 `system`/`custom`/`category:<name>`/`dir:<path>` 原样保存。
- 来源即轮播来源：所有改变当前来源的操作（来源下拉切换、分类菜单「查看该分类」、
  添加文件夹、移除当前文件夹来源、浏览/拖入文件、分类重命名/删除）都会即时写回
  `slideshow.json`（例外：轮播开启且当前来源为分类/文件夹时，浏览/拖入外部文件会
  保留当前来源，交由插件按方案 A 自动加入）；启动时恢复来源过滤与播放顺序。若保存的分类或文件夹来源已不存在
  （分类被删、文件夹不在 `folders.json` 中），自动回退「全部壁纸」并把 `source` 写回
  `"all"`；合法但已不存在的来源与非法值都不会阻塞启动。
- 播放顺序在底部「播放顺序(O)」选择，切换即写回；读取时非法值回退 `random`。
- 锁屏跟随在底部「锁屏跟随桌面背景」复选框切换，即时写回 `lockFollow`；插件关闭跟随时
  也会写回 `false`，chooser 在之后修改来源/顺序时会采用磁盘上的 `lockFollow`，不用
  旧窗口内存值覆盖插件决定。

### `categories.json` / `folders.json`：播放列表的路径来源

- `categories.json`（chooser 既有格式）：
  `{"version":1,"categories":[{"name":"风景","paths":["/abs/file-or-dir", ...]}]}`。
  当 `slideshow.json` 的 `source` 为 `category:<name>` 时，插件读取 `categories.json`、
  按 `name` 匹配该分类，并解析其 `paths`：路径是壁纸文件则直接收录，是目录则递归扫描；
  缺失路径只记录告警。
- `folders.json`（chooser 文件夹来源持久化）：
  `{"version":1,"folders":["/abs/path", ...]}`（canonical 路径、去重）。
  chooser 只把 `folders.json` 中持久化的文件夹作为可选 `dir:<path>` 来源；
  插件对 `dir:<abs-path>` 直接递归扫描该目录；`all` 来源也会合入 `folders.json` 中的
  全部文件夹。
- 轮播池（**图片与视频混合**，按 GIO 内容类型校验，canonical 路径去重并升序排序）：
  - `all`：系统壁纸目录 + 自定义壁纸库 + 所有分类的 `paths` + 所有 `folders.json` 目录；
  - `system`：`/usr/share/wallpapers/deepin`、`/usr/share/wallpapers/gxde`；
  - `custom`：`$XDG_CONFIG_HOME/deepin/dde-daemon/appearance/custom-wallpapers`；
  - `category:<name>`：`categories.json` 中该分类的 `paths`（文件或目录）；
  - `dir:<abs-path>`：该文件夹递归扫描。
  缺失目录/空池只记录告警、不切换壁纸。
  说明：chooser 界面里的「系统壁纸」浏览视图还会扫描 `/usr/share/backgrounds`、XDG 数据目录等
  本地系统目录；轮播插件侧的 `system` 池固定为上面两个 GXDE 系统目录。
- 支持格式：图片 `jpg/jpeg/png/bmp/tiff/tif/gif`，视频 `mp4/mkv/webm/avi/mov/m4v/mpg/mpeg/wmv/flv/ts/3gp/ogv`；
  扩展名过滤后再用 GIO content-type 校验，伪扩展名/不可读文件会被剔除。

### `slideshow-state.json`：插件状态

插件原子写入（临时文件 + rename）：

```json
{
  "version": 1,
  "source": "all",
  "order": "random",
  "last_change": 1766123456,
  "last_file": "/abs/path/to/wallpaper",
  "showed": ["/abs/path/a", "/abs/path/b"]
}
```

- 记录上次切换时间、上一张文件与本轮已展示列表（`showed`）。
- `source`/`order` 与 `slideshow.json` 不一致时重置 `last_file`/`showed`；
  配置源/序变化、配置热重载时同样重置并重排定时器。
- 状态文件由插件维护，chooser 不写；`slideshow.json`、`categories.json`、`folders.json`
  变化由插件通过 `Gio.FileMonitor` 防抖热重载。

### 轮播间隔策略

底部「更改图片时间间隔(N)」写入的仍是 gsettings `com.deepin.dde.appearance`
的 `wallpaper-slideshow` 键：
`""` 关闭 / 秒数 / `login` / `wakeup`。chooser 写入该键（schema 存在时权威路径），
并异步写 daemon `WallpaperSlideShow` 属性做兼容；插件监听 gsettings 变化并据此调度：

- 秒数：启动/策略变化后先等待 N 秒再首次切换，此后每 N 秒切换一次；策略变化时
  取消旧定时器并按新间隔重排。
- `login`：插件启动时检查当前登录会话标记
  （`/run/user/<uid>/gxde-daemon-wallpaper-slideshow-login`，内容为 `XDG_SESSION_ID`
  或 `/proc/self/sessionid`），与标记不同则切换一次并写入标记；每个登录会话一次。
  运行中把策略切到 `login` 不会立即切换，将在下次登录/插件启动时生效。
- `wakeup`：订阅 system bus 上 logind 的 `PrepareForSleep`，睡眠恢复
  （`before=false`）时若策略为 `wakeup` 则切换一次；不设定时器。logind 不可用时记录告警。
- 配置变化（`slideshow.json`/`categories.json`/`folders.json`）通过文件监视防抖热重载：
  源/序变化重置状态并重排定时器；仅分类/文件夹内容变化则在下次切换时重新扫描池。

### 自定义壁纸库保留策略（retention v1）

`custom-wallpapers` 可能因手动设置或旧面板回退而增长；本程序、deepin-daemon 与桌面面板
对齐以下保留策略：

- 管理对象：`$XDG_CONFIG_HOME/deepin/dde-daemon/appearance/custom-wallpapers` **顶层**
  常规文件中的图片/视频（扩展名白名单与轮播池一致）；不删除目录、符号链接、未知扩展名文件。
- 上限：受管理文件（图片+视频合计）最多 10 个。
- pinned（永不自动清理）：
  1. gsettings `com.deepin.dde.appearance background-uris` 中全部本地路径（所有工作区）；
  2. 当前视频恢复配置 `~/.config/GXDE/dde-file-manager/dynamicWallpaper` 中记录的路径
     （trim 后非空）；
  3. `categories.json` 中所有属于库内的 paths（绝对路径）；
  4. 本次持久化/复用所 keep 的路径（防御性保留）。
- 非 pinned 按 mtime 最旧优先删除，直到受管理总数不超过 10（即自动保留最近的未 pinned
  文件；pinned 占用名额）；pinned 数量超过 10 时不再保留任何非 pinned（pinned 永不自动
  删除）；删除失败只记录警告，不阻断壁纸切换。
- 复用库内已有文件时更新 mtime，使最近使用的不被淘汰。
- 大文件例外（库外文件）：库外单文件大小 >= 100 MiB（100 × 1024 × 1024 字节）时
  **不复制**、不进入 `custom-wallpapers`，也不触发 retention；
  `persistWallpaperToLibrary()` 直接返回原文件 canonical 路径。只有库外 < 100 MiB 的
  文件才拷入库并执行清理。库内已存在的大文件仍先按库内文件处理（刷新 mtime 并执行
  retention，与面板/daemon 顺序一致）。被引用的大文件不占库空间，但原文件移动/删除后
  该条目会失效。
- 触发时机：手动持久化路径（`persistWallpaperToLibrary()`：浏览选择/拖入图片，以及面板
  不可用时的动态壁纸兜底）：库内文件（含大文件）刷新 mtime 并执行 retention；库外文件
  < 100 MiB 才拷贝/复用并执行 retention；库外 >= 100 MiB 不复制也不清理。仅为高亮或
  直接写 gsettings `background-uris` 的缩略图点击不会拷贝、也不触发 retention。轮播使用面板 transient
  接口不拷贝入库，因此不会因轮播累积文件。
- 手动删除入口保持可用：右键自定义壁纸「删除」、多选模式「删除所选」可随时清理库内文件；
  retention 只提供自动上限。
- 方案 A 自动加入不改变上述库保留：`category` 直接引用原路径（不新增库文件）；
  `dir` 文件夹里的复制/软链接放在用户文件夹中，不计入 `custom-wallpapers` 上限，也不受
  retention 清理；其中 >= 100 MiB 使用软链接、不复制。
- 手动壁纸原始路径标记文件位于
  `~/.config/GXDE/dde-file-manager/lastWallpaperSource.json`，不进入
  `custom-wallpapers`、不参与 retention；删除/损坏标记只会让插件回退使用当前壁纸路径。

## 界面

- **页签**：桌面壁纸 / 锁屏壁纸 / 屏保。独立窗口下页签放进 `DTitlebar`
  （DTK `DTabBar` + 应用图标，参考 gxde-editor / gxde-system-assistant）；
  嵌入控制中心等没有 `DTitlebar` 的场景自动回落为控件内顶部页签。
- **图标与桌面入口**：`data/gxde-wallpaper-chooser.svg` + 16–256px PNG 安装到
  hicolor 图标主题，`data/gxde-wallpaper-chooser.desktop` 安装到 applications
  （含 `StartupWMClass`，Dock 能正确匹配运行中的窗口；`NoDisplay=true`
  使其不出现在启动器中）；窗口内嵌同名 PNG 资源，从构建目录直接运行也能显示图标。
- **轮播来源与播放顺序**：顶部「图片位置(L)」来源下拉同时作为轮播来源，底部
  「更改图片时间间隔(N)」/「播放顺序(O)」/「锁屏跟随桌面背景」仅桌面模式显示。
  来源/顺序/锁屏跟随即时写入 `slideshow.json`，间隔策略写 gsettings，启动时恢复；
  来源/顺序下拉带 tooltip 说明「开启轮播后按当前
  「图片位置」来源与「播放顺序」自动切换桌面壁纸（图片与视频混合）」。若保存的来源
  已不存在则回退「全部壁纸」并写回 `all`。
- **显示方式（图片位置(P)）**：桌面与锁屏共用同一份显示方式设置，锁屏目标下也显示
  该下拉，切换后同时作用于桌面与锁屏；仍只写 `wallpaperDisplayMethod` 文件与
  `picture-options` gsettings，不引入锁屏专用值。
- **自定义分类**：壁纸页「分类(C)...」新建/重命名/删除分类，右键任意壁纸加入或
  移出分类；来源下拉中出现「分类：X」过滤项，「全部壁纸」视图顶部显示分类分组。
  分类可作为轮播来源（`category:<name>`）；软件不内置任何分类，全部由用户创建。
- **多选批量管理**：点「多选」后自定义壁纸右上角出现复选框（系统壁纸不可勾选），
  选中多张后可「加入分类...」——在对话框中用三态复选框一次调整一个或多个分类的
  归属（半选表示只有部分选中壁纸属于该分类），也可直接新建分类并全部加入；
  「删除所选」会确认后从磁盘移除这些壁纸文件。多选仅用于批量归类/删除，不改变轮播池。

## 功能与底层契约

- **单击缩略图立即应用（手动设置）**：
  - 静态图：`applyWallpaper(path)` 直接交 `AppearanceClient::applyWallpaper`：
    Wayland 下直接写 gsettings `com.deepin.dde.appearance background-uris[0]`；
    X11 下写 gsettings `com.deepin.wrap.gnome.desktop.background picture-uri` 并广播
    `Appearance.Changed("background", uri)` 驱动桌面面板即时重载，同时异步调用
    `com.deepin.daemon.Appearance.Set("background", uri)` 作真实 deepin 兼容
    （GXDE X11 上该 Set 经 `com.deepin.wm` 桥可能无效，gsettings 写成功时不再以
    Set 结果决定成败信号；仅在 gsettings 写失败时等待 daemon Set 结果）。
  - 视频：经桌面面板持久化 `SetDynamicWallpaper(path)` 生效；面板负责拷贝入库
    （custom-wallpapers）、写恢复配置 `~/.config/GXDE/dde-file-manager/dynamicWallpaper`
    并用播放器循环；面板不可用时兜底写该恢复配置。静态图与视频互斥：应用静态图前
    会显式停用动态壁纸。
  - 缩略图点击（含右键「设为桌面壁纸」）直接使用条目已有路径，**不会额外拷贝、不触发
    retention**；只有「浏览→选择图片/动态壁纸」或拖入文件才会走
    `persistWallpaperToLibrary()`：库外 < 100 MiB 的图片按 md5 命名拷入自定义壁纸库
    （已存在则复用并刷新 mtime）并执行 retention；库外 >= 100 MiB 不复制、直接引用原路径；
    已在库内的文件（含大文件）刷新 mtime 并执行 retention。视频交面板持久化
    `SetDynamicWallpaper`（面板不可用时兜底写恢复配置）。随后立即应用。
  - 手动设置保持持久化：小图浏览/拖入会进入自定义壁纸库，视频由面板入库/记录；桌面面板的
    持久化 `SetWallpaper`/`SetDynamicWallpaper` 也用于手动设置/旧版回退并会拷入库；
    轮播插件优先使用 transient 非持久化接口，两者互不混淆。
  - 当前壁纸高亮：`AppearanceClient::currentWallpaper()` 优先读取 gsettings
    `background-uris[0]`（非空时），否则回退 D-Bus `Background` 属性；这样 X11 下
    轮播/面板只更新 `background-uris` 时，重新打开窗口也能同步高亮。
- **手动设置与轮播的交互**：
  - 壁纸页单击缩略图或右键「设为桌面壁纸」：按上面的静态/视频路径立即应用；
    右键「设为锁屏壁纸」或锁屏页签单击则优先经 gxde-lock 2.x 的
    `top.gxde.Lock.SetLockWallpaperOverride(path)` 设置锁屏壁纸（图片、视频均可：
    gxde-lock 会把图片保存为 `~/.local/share/gxde-lock/lock-wallpaper-override`
    静态副本并转发 gxdm 登录界面；视频只记录为当前会话锁屏媒体并由锁屏按原路径
    引用，不复制到图片 override，gxdm 不播放视频），不改桌面壁纸；仅图片在服务
    不可用或调用失败时才回退旧 gxdm 的
    `top.gxde.DisplayManager.SetLockWallpaperOverride(path)`，视频不会回退到 gxdm。
  - 文件管理器右键「设为壁纸」：静态图走文件管理器设置流程（Wayland 持久化图片后写
    `background-uris[0]`；X11 调 daemon `Appearance.Set("Background", path)`），并同步
    gxdm 锁屏覆盖；右键「设为动态壁纸」调用桌面面板持久化
    `SetDynamicWallpaper(path)`（面板不可用时写恢复配置兜底）。
  - 轮播关闭（间隔设为关闭 `""`）：手动设置后保持手动结果，不会自动切换。
  - 轮播开启（秒数/login/wakeup）时：手动设置立即生效，插件检测到手动变更后会**重排
    计时**，并按**方案 A** 把当前壁纸自动加入当前来源：
    - 来源 `category:<name>`：直接把**原始文件路径**加入该分类（写 `categories.json`）；
      同路径或同文件名+大小+MD5 已存在时不重复，同名不同内容保留两者、绝不替换；
      不会自动创建「未命名分类」，分类仍可手动新建/重命名/删除。
    - 来源 `dir:<folder>`：原文件本来就在该文件夹内（含子目录）→ 什么都不做；外部文件
      < 100 MiB → 复制一份进文件夹；>= 100 MiB → 在文件夹内建**软链接**指向原始文件
      （不复制大文件，绝不链接会被清理的 `custom-wallpapers` 缓存）；重名加 ` (1)`、
      ` (2)` 后缀；按「文件名+大小→MD5」去重，同名不同内容绝不互相覆盖。
    - 来源 `all`/`system`/`custom` 或轮播关闭：不自动加入（`all`/`custom` 下手动小文件
      已在自定义壁纸库中自然入池）。
    - 自动加入成功/已存在后，后续顺序/随机从实际加入的池内条目继续；加入失败/跳过则
      仍按原 playlist 继续。轮播**默认不会因手动设置停止**；要停止自动切换，请在壁纸页
      把「更改图片时间间隔」设为关闭。
    - 已打开的 chooser 窗口可能需重新打开（或重新加载）才能看到插件新增的分类/文件夹
      条目；配置已经写盘，后续轮播会按新列表继续。
  - **原始路径标记**：手动设置桌面壁纸时（缩略图单击/右键、浏览/拖入、文件管理器右键），
    chooser/面板/FileUtils 会把原始文件 canonical 路径写入
    `~/.config/GXDE/dde-file-manager/lastWallpaperSource.json`（JSON
    `{"version":1,"path":...,"kind":"image|video","updated":<ms>}`；锁屏/纯色/轮播
    transient 切换不写）。插件只在标记与当前壁纸内容匹配（同 canonical 或同大小+MD5）
    时采用，用于保留原始文件名、避免把软链接指向库内副本；标记不写入自定义壁纸库、
    不参与 retention。
  - 手动检测限制（与插件实现同步）：手动设置与当前壁纸完全相同可能不触发 gsettings
    `background-uris` 事件，不会重排计时/自动加入；轮播切换/插件自应用后的抑制窗口
    （约 2 秒）内发生的手动设置可能被忽略；重选之前播放过的图片若落在该窗口内可能暂不
    识别，窗口结束后可被识别。
- **锁屏跟随桌面背景（`lockFollow`，默认关）**：
  - 开启后，轮播切换以及手动设置桌面图片或视频时，插件会把锁屏媒体同步为同一项
    （调用 gxde-lock 的 `top.gxde.Lock.SetLockWallpaperOverride`）。图片保存静态副本
    并转发 gxdm，登录界面的静态图会跟随；视频由锁屏按原路径引用并记录媒体类型，
    不复制、不转发 gxdm，登录界面继续使用静态回退图。
  - **手动设置锁屏壁纸会关闭跟随**：在锁屏页单击/右键、锁屏页浏览/拖入时，chooser
    先把 `lockFollow` 置为 `false` 再设置锁屏；通过控制中心/文件管理器/gxde-lock 等
    外部方式手动换图或清除锁屏时，插件检测到 override 文件内容与上次同步不一致也会
    自动关闭跟随并保留手动锁屏。
  - 关闭跟随：停止同步，锁屏保持当前媒体不动；重新开启会用当前桌面背景（图片或视频）
    覆盖锁屏。
  - 跟随记录由插件保存在 `lock-follow-state.json`（不写入 `slideshow-state.json`），
    切换 `lockFollow` 不会重置轮播进度或定时器；旧 gxdm-only 回退路径无法检测手动
    锁屏变更。
- **桌面壁纸 / 锁屏壁纸分离**：顶部「壁纸」页签只改桌面（静态图走
  Appearance/gsettings，视频走桌面面板）；「锁屏」页签通过 gxde-lock 的
  `top.gxde.Lock.SetLockWallpaperOverride(path)` 单独设置锁屏壁纸，用
  `top.gxde.Lock.LockWallpaperOverride()` 回读当前会话锁屏媒体路径并高亮；仅图片
  在 `top.gxde.Lock` 不可用或 D-Bus 调用失败时回退 gxdm 的
  `top.gxde.DisplayManager`（视频不回退，gxdm 不播放视频）。锁屏页签同样显示图片
  与视频条目，视频沿用桌面视频的首帧缩略图与播放角标；点击后经同一个
  `top.gxde.Lock.SetLockWallpaperOverride(path)` 应用，视频由锁屏按原路径引用，
  不会复制到图片 override。锁屏快照同样参与「取消」恢复，原本没有覆盖时取消会清除覆盖。
  由于 gxde-lock 对图片保存的是 override 静态副本（旧 gxdm 也只保存图片副本），
  chooser 在设置成功时把用户选择的原始路径记到
  `~/.config/GXDE/gxde-wallpaper-chooser/lock-wallpaper-source.json`；重新打开窗口时
  若回读路径为副本且内容与原始文件一致（同大小+MD5）则高亮/快照映射回原条目，视频
  本身按原路径返回直接匹配，否则回退副本路径。清除锁屏覆盖或通过外部工具换图后该
  标记会被清除/忽略。
- **来源与分组（chooser 视图）**：「图片位置」下拉按条目的来源过滤：`all` 全部壁纸、
  `system` 系统壁纸目录（`/usr/share/wallpapers`、`/usr/share/backgrounds` 等）、
  `custom` daemon 自定义壁纸库、`dir:<根目录>` 用户通过「浏览」添加并持久化的
  文件夹来源；用户自定义分类以 `category:<名称>` 出现在下拉中。分组标题由条目的
  `group` 决定：系统壁纸取壁纸根目录下的一级子目录名，自定义壁纸库统一为
  「自定义壁纸」，已添加的文件夹来源统一取根目录名（含其所有子目录中的图片/视频），
  纯色壁纸单独成组。来源下拉当前选中项同时就是轮播来源（见配置契约）。
- **浏览选择文件与拖拽**：「浏览(B)...」为菜单按钮——「选择文件夹(F)...」递归扫描目录
  加入来源，并把该文件夹写入
  `~/.config/GXDE/gxde-wallpaper-chooser/folders.json`（`{"version":1,"folders":[...]}`，
  绝对路径规范化去重，QSaveFile 原子写入）；启动与重载时自动读取并重新扫描这些目录，
  使它们出现在「图片位置」下拉和「全部壁纸」分组中；添加成功后来源切到该文件夹并
  写入 `slideshow.json`。一个已添加文件夹（含所有子目录）中的条目统一归属
  `dir:<根目录>` 来源、以根目录名为分组，避免递归扫描时按直接父目录拆成多个来源。
  系统壁纸根目录（`/usr/share/wallpapers`、`/usr/share/backgrounds`、
  `/usr/local/share/wallpapers`、`/usr/local/share/backgrounds` 及 XDG 数据目录下的
  `wallpapers`/`backgrounds`）、自定义壁纸库及其子目录/祖先目录
  （含 `/`、`$HOME`、`~/.config` 等）是保留目录，添加时会弹出警告并拒绝写入；
  `folders.json` 老数据/手工编辑中的这类目录会在加载时被剔除并原子写回清理后的
  `folders.json`（保留有效普通目录及顺序，不删磁盘文件），不会把 system/custom 条目
  劫持为 `dir:` 来源；若当前轮播来源正指向被剔除的文件夹，按来源不存在回退「全部壁纸」
  并写回 `all`。菜单中的「移除当前文件夹来源」仅当前来源为已添加文件夹时可用，移除会
  写回 `folders.json` 并把来源回退「全部壁纸」（同步写回 `slideshow.json`），磁盘文件
  不删除；仍归属其它已添加文件夹（如嵌套来源）的条目会回落到父来源，自然归属
  system/custom 的条目始终保留原归属。
  「选择图片或动态壁纸(P)...」选中单个文件后立即应用（即上述手动设置：库外小图入库/
  库内文件刷新/库外大文件引用原路径；桌面目标下视频交面板，锁屏目标下视频经
  gxde-lock 按原路径引用、不复制/不入库）；窗口接受拖放，拖入图片/动态壁纸
  同样按上述规则入库/引用并立即应用（多选取第一个可用的，锁屏目标也接受视频），
  拖入文件夹等同「浏览文件夹」，悬停时页面显示提示遮罩，非图片/视频/文件夹内容光标
  显示禁止。轮播关闭（或当前来源为全部/系统/自定义）时，应用后来源切到新条目所在
  分组并写回 `slideshow.json`；若轮播已开启且当前来源是分类/文件夹，则**保留当前
  来源不切换**（否则插件会把来源看成 custom 而无法按方案 A 自动加入当前分类/文件夹），
  由插件负责把原始路径加入分类或复制/软链接进文件夹，新增条目可能需重新打开窗口后才
  显示。
- **用户自定义分类**：分类是虚拟归类，不移动/复制壁纸文件；同一张壁纸可属于多个
  分类。新建/重命名/删除、右键加入/移出、「新建分类并加入」均在壁纸页完成；
  多选模式下还可选中多张自定义壁纸后批量加入/移出一个或多个分类。分类列表持久化在
  `~/.config/GXDE/gxde-wallpaper-chooser/categories.json`（JSON，路径为绝对路径），
  轮播插件按 `category:<name>` 读取。当前来源为某分类时：重命名会同步把
  `slideshow.json` 的来源改为新名字；删除会回退「全部壁纸」并写回 `all`。
  「全部壁纸」视图把分类作为置顶分组，来源下拉提供「分类：X」过滤；软件不内置
  风景、美食等任何分类，只提供创建能力。
- **图片位置(P)**：桌面与锁屏共用同一显示方式，写
  `~/.config/GXDE/dde-file-manager/wallpaperDisplayMethod`（桌面面板
  fileWatcher 即时刷新）+ `picture-options` gsettings 双写；不设锁屏专用字段。
- **壁纸轮播（gxde-daemon `wallpaper-slideshow` 插件）**：
  - 调度器在 `gxde-daemon` 的 `wallpaper-slideshow` 插件中，由 `gxde-daemon-manager`
    登录会话监督启动；chooser 只负责写 `slideshow.json`、`categories.json`、
    `folders.json` 与 gsettings 间隔策略，本身不做定时切换。
  - 轮播池按 `slideshow.json` 的 `source` 解析：`all`（系统目录 + 自定义壁纸库 +
    所有分类 `paths` + 所有 `folders.json` 目录）、`system`、`custom`、
    `category:<name>`（读取 `categories.json` 的 `paths`，文件或目录均可）、
    `dir:<abs-path>`（读取/递归扫描该文件夹）；**图片与视频混合**，按 GIO 内容类型
    校验并按 canonical 路径去重、升序排序。空池/缺失路径仅告警、不切换。
  - 播放顺序：`sequential` 按 canonical 路径升序取 `last_file` 的下一张，末尾回绕；
    `reverse` 按降序取上一张，末尾回绕；`random` 从未展示的壁纸中随机选取，
    `showed` 去重至一轮播完再重置，池大于 1 时尽量避免与 `last_file` 立即重复。
    每次切换写入 `slideshow-state.json`（`source`/`order`/`last_change`/`last_file`/`showed`）；
    源/序变化或与配置文件不一致时重置 `last_file`/`showed`。
  - 失效项与空池：池解析阶段过滤不存在/不可读/扩展名或 GIO content-type 无效的文件；
    切换时若目标文件失效/不可读或面板拒绝，跳过并在本轮内尝试下一个（随机顺序标记
    `showed`、顺序/倒序推进 `last_file`，最多尝试池大小次），**不删除用户文件**；
    `last_file` 不在当前池中时：顺序从第一张开始、倒序从最后一张开始、随机重新选取。
  - 全部失效回退：若池为空或整轮候选全部失效/被拒，不再停在当前壁纸，而是按
    **默认壁纸 → 自带壁纸逐个尝试 → 黑色底** 逐级回退；该回退不覆盖
    `slideshow-state.json` 中的轮播进度（`last_file`/`showed` 不因回退被改写），
    也不删除任何失效文件。
  - 间隔策略见「配置契约 → 轮播间隔策略」：gsettings 秒数 / `login`（每登录会话一次）
    / `wakeup`（睡眠恢复一次）/ 关闭；配置防抖热重载。
  - **切换路径（优先不落库的 transient 接口，避免轮播把几百张壁纸拷入
    custom-wallpapers 撑爆磁盘）**：
    - 静态图片：先尽力调用桌面面板 `SetDynamicWallpaperTransient("")` 停视频
      （方法不存在/失败时回退 `SetDynamicWallpaper("")`），再调用桌面面板
      `SetWallpaperTransient(path)`；面板负责应用/刷新，不拷贝原图。
    - 视频：调用桌面面板 `SetDynamicWallpaperTransient(path)`；不拷贝原视频。
    - 回退（面板 < 6.4.39、方法不存在或调用失败）：静态图片调用 deepin-daemon
      `com.deepin.daemon.Appearance.Set("background", file:// URI)`（其 Prepare 最多保留
      10 张自定义壁纸，可能把非系统图拷入 custom-wallpapers），再失败则写 gsettings
      `background-uris[0]`（保留其它工作区）；不会回退到会拷贝的面板 `SetWallpaper`。
      视频回退旧面板 `SetDynamicWallpaper(path)`（旧面板会拷贝视频入 custom-wallpapers，
      插件记录告警）一次；若旧面板也失败，不会对同一视频再次重试，而是换下一候选/
      进入全部失效回退链。
    - 应用/刷新由桌面面板负责：面板内部经 deepin-daemon `Appearance.Set` 与 gsettings
      兜底；deepin-daemon 4.0.22+ 在 `com.deepin.wm.ChangeCurrentWorkspaceBackground`
      失败（GXDE Wayland/flakewm 无此方法）时回退更新
      `com.deepin.dde.appearance background-uris[0]`，桌面面板监听刷新。插件只在面板
      调用失败时自行走上述 deepin-daemon/gsettings 兼容回退。
  - 手动「设为壁纸」不走 transient：库外小图由 chooser 拷入库后应用、库外大文件引用
    原路径、库内文件直接使用；视频经面板持久化 `SetDynamicWallpaper` 入库/记录；因此
    手动设置会保留在「自定义壁纸」或原路径，而轮播（新面板 + transient）不会不断累积文件。
- **屏保**：`com.deepin.ScreenSaver`（可激活服务，直接方法调用触发激活，不可用
  `isServiceRegistered` 预检）。等待时长同时写 battery/linePower，与旧实现一致。
  GXDE 会话栈上该服务会把超时属性转发给 `org.deepin.dde.Power1`——此服务在 GXDE
  不存在（只有旧名 `com.deepin.daemon.Power`），写入被静默丢弃、读取恒为 0。
  因此等待时长的权威路径是 gsettings `com.deepin.dde.power
  {line-power,battery}-screensaver-delay`（schema 存在时优先走它）：dde-session-daemon
  电源模块据此设置 X 空闲超时，空闲到期经 `HandleIdleOn` → `com.deepin.ScreenSaver.Start()`
  启动屏保；schema 不存在（上游 deepin v23+）则回退 D-Bus 属性。
- **取消 / 保存**：分类、文件夹来源、轮播来源与播放顺序（`categories.json`、
  `folders.json`、`slideshow.json`）均为即时持久化，**不在取消回滚范围内**；
  「取消」恢复打开窗口时的快照——桌面/锁屏壁纸、显示方式（桌面/锁屏共用）、轮播间隔策略（gsettings）、
  屏保、动态壁纸状态与「锁屏跟随桌面背景」开关（`lockFollow`）；「保存修改」即关闭窗口。
- **视频动态壁纸（手动）**：壁纸目录扫描同时收录视频（mp4/mkv/webm/avi 等，按内容
  MIME 判断），缩略图为 `QMediaPlayer` 抓取的首帧（8 秒超时/失败给播放三角占位图），
  卡片带播放角标。桌面目标单击即经桌面面板 `com.deepin.dde.desktop.SetDynamicWallpaper` 生效
  （持久化：面板负责拷贝入库、写恢复配置与循环播放；面板不可用时兜底写
  `~/.config/GXDE/dde-file-manager/dynamicWallpaper` 恢复配置）。锁屏目标同样显示
  视频条目（首帧缩略图/播放角标），单击经 gxde-lock 的
  `top.gxde.Lock.SetLockWallpaperOverride(path)` 设置锁屏，由锁屏按原路径引用，
  不调用桌面面板、不复制到图片 override。桌面目标下静态壁纸与动态壁纸互斥：单击
  静态图片会显式停用动态壁纸；打开窗口时生效的视频动态壁纸会被高亮，取消时按快照恢复。
- **纯色壁纸**：「全部壁纸」视图在「自定义壁纸」「系统壁纸」之后追加「纯色壁纸」分组，
  含一组预设纯色缩略图与末尾的「自定义颜色」入口。单击预设色即按主屏分辨率生成纯色 PNG
  并像普通静态壁纸一样应用（桌面/锁屏皆可用）；单击「自定义颜色」会弹出 Qt 选色对话框
  （`QColorDialog`），确认后把该颜色加入用户纯色列表（持久化于
  `~/.config/GXDE/gxde-wallpaper-chooser/solid-colors.json`，重载后仍在），生成并应用，
  当前生效色在分组中高亮；用户自行添加的颜色可右键「删除此颜色」移除。生成的纯色 PNG
  落在独立目录 `~/.config/GXDE/gxde-wallpaper-chooser/solid-wallpapers`，不进入「自定义壁纸」
  或轮播池，避免与普通壁纸重复。纯色为虚拟条目，不参与轮播（见已知限制）。

## 控制中心集成（向左弹出）

控制中心的「向左弹出」是 `Frame::pushWidget` 栈内翻页动画（右进左出，
`gxde-control-center/src/frame/framewidget.cpp`），接入方式：

1. 控制中心链接本仓 `libgxde-wallpicker`，或直接 `add_subdirectory` 本仓；
2. 在 `src/frame/modules/personalization/personalizationwidget.cpp` 的次级菜单树中
   加一个 `NextPageWidget` 条目（现有条目硬编码于该文件 :86-161）；
3. 点击回调里 `m_frameProxy->pushWidget(this, page)`，page 内嵌
   `GxdeWallpaper::PickerWidget` —— 翻页动画自动获得；
4. 连接 `PickerWidget::accepted/rejected` → `popWidget`。

嵌入场景没有 DMainWindow 的 `DTitlebar`，`PickerWidget` 会显示自带的顶部
`DTabBar` 页签；独立窗口则由 `main.cpp` 把同一个页签 widget 放进标题栏并隐藏
内置顶栏（`setHeaderVisible(false)`）。

注意：控制中心的插件通道（`plugins/`）当前是死代码（`loadPlugins()` 被注释），
需走内建模块注册路径。

## 已知限制

- **版本不配套时的轮播行为**：
  - 缺少 `gxde-desktop-panel` 6.4.39+ 的 transient 接口时，轮播静态图回退
    deepin-daemon `Appearance.Set`（Prepare 可能把非系统图拷入自定义壁纸库并只保留
    最近 10 张）/gsettings；视频回退旧 `SetDynamicWallpaper`，旧面板会拷贝视频入库。
  - `deepin-daemon` 4.0.21 及更早仍带内建轮播调度；与本插件同时存在可能重复切换，
    需使用 4.0.22+。`gxde-daemon` < 1.3.24 没有 `wallpaper-slideshow` 插件，
    chooser 写入的 `slideshow.json` 不会触发自动轮播。
  - `gxde-daemon` < 1.3.26 不支持视频锁屏跟随；请配套 1.3.26+。`gxde-lock`
    不可用而回退 `top.gxde.DisplayManager` 时，无法检测外部
    手动锁屏变更。
- **纯色壁纸不参与轮播**：纯色预设/自定义颜色是 `solidcolor:` 虚拟条目，不对应轮播池
  文件；如需轮播纯色，可先生成/放入图片文件并加入文件夹或分类来源。
- **屏保不参与壁纸轮播**：轮播只切换桌面壁纸；屏保不参与；锁屏仅在开启「锁屏跟随
  桌面背景」时跟随当前图片或视频。
- **不提供逐张勾选参与轮播**：用「分类」或「文件夹」来源即可精确限定轮播池；
  多选仅用于批量归类/删除，不改变轮播池。
- **`login` 运行期切换**：运行中把间隔策略改为 `login` 不会立即换图，将在下次登录
  （插件/会话启动）时生效；`wakeup` 依赖 system bus 上的 logind `PrepareForSleep`，
  该服务不可用时只记录告警、不会自动切换。
- **空池/缺失来源/失效文件**：来源目录或分类被删、为空、文件不可读/无效时会被过滤；
  切换遇到失效项会尝试本轮下一个且不删除文件；池为空或全部失效时按「默认壁纸 →
  自带壁纸逐个尝试 → 黑色底」回退，不覆盖轮播进度。chooser 下次启动若发现保存来源
  已不存在则回退「全部壁纸」并写回 `all`。
- **库外 >= 100 MiB 大文件引用原路径**：库外大文件浏览/拖入不拷入 `custom-wallpapers`，
  也不触发 retention；原文件移动/删除后壁纸条目会失效（需重新添加/设置）。库内已有
  大文件仍刷新 mtime 并受 retention v1 管理；小文件照常拷入库并受上限约束。
- **界面「系统壁纸」与插件 `system` 池范围略有差异**：界面浏览还包含
  `/usr/share/backgrounds` 等本地扫描目录；插件 `system` 池固定为
  `/usr/share/wallpapers/deepin` 与 `/usr/share/wallpapers/gxde`，需要其它目录时
  请添加为文件夹来源（`dir:`）或加入分类（`category:`）。

## 已知问题

- 启动时 `QImage::scaled: Image is a null image` ×3：DTK 内部警告（最小 DMainWindow
  复现同样出现），与本仓代码无关，无害。
- `DTypographyLabel` 不可用：DTK 6.0.1 在本环境 `changeEvent→setFont` 无限递归致栈溢出，
  标题改用普通 `QLabel` 实现。
