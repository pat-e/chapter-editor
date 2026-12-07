#include "mainwindow.hpp"

#include "chapterlist.hpp"
#include "icons.hpp"
#include "keyframes.hpp"
#include "mpvwidget.hpp"
#include "theme.hpp"
#include "timelinewidget.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <mpv/client.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace {

constexpr double kEpsilon = 0.0005;

const QStringList kVideoExtensions = {
    QStringLiteral("mkv"), QStringLiteral("mk3d"), QStringLiteral("mka"), QStringLiteral("webm"),
    QStringLiteral("mp4"), QStringLiteral("m4v"),  QStringLiteral("mov"), QStringLiteral("avi"),
    QStringLiteral("ts"),  QStringLiteral("m2ts"), QStringLiteral("mts"), QStringLiteral("wmv"),
    QStringLiteral("flv"), QStringLiteral("mpg"),  QStringLiteral("mpeg"), QStringLiteral("ogv"),
};

bool isMatroska(const QString& path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    return ext == QLatin1String("mkv") || ext == QLatin1String("mka") || ext == QLatin1String("mk3d") ||
           ext == QLatin1String("mks") || ext == QLatin1String("webm");
}

std::string toUtf8(const QString& s) { return s.toUtf8().toStdString(); }
QString fromUtf8(const std::string& s) { return QString::fromUtf8(s.data(), static_cast<int>(s.size())); }

QString formatTime(double seconds) { return QString::fromStdString(formatTimeDisplay(seconds)); }

QToolButton* makeToolButton(const QIcon& icon, const QString& tip, QWidget* parent) {
    auto* b = new QToolButton(parent);
    b->setIcon(icon);
    b->setIconSize(QSize(20, 20));
    b->setToolTip(tip);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setAcceptDrops(true);
    setWindowIcon(appIcon());

    mkvmerge_ = findToolExecutable("mkvmerge");
    mkvextract_ = findToolExecutable("mkvextract");

    buildActions();
    buildUi();
    buildMenus();

    const QByteArray geometry = settings_.value(QStringLiteral("window/geometry")).toByteArray();
    if (!geometry.isEmpty()) restoreGeometry(geometry);
    else resize(1400, 860);
    const QByteArray splitterState = settings_.value(QStringLiteral("window/splitter")).toByteArray();
    if (!splitterState.isEmpty()) splitter_->restoreState(splitterState);

    if (!mkvmerge_) {
        statusBar()->showMessage(tr("mkvmerge (MKVToolNix) not found: exporting MKV files is disabled. "
                                    "Saving chapter XML still works."),
                                 15000);
    }
    refreshChapters();
}

MainWindow::~MainWindow() {
    cancelKeyframeScan();
    cancelExportAndWait();
}

// ---------------------------------------------------------------------------------------------
// UI construction

void MainWindow::buildActions() {
    auto make = [this](const QString& text, const QList<QKeySequence>& keys, auto slot) {
        auto* a = new QAction(text, this);
        a->setShortcuts(keys);
        a->setShortcutContext(Qt::WindowShortcut);
        connect(a, &QAction::triggered, this, slot);
        addAction(a);  // Keep shortcuts active even when menus are hidden (fullscreen).
        return a;
    };

    openAct_ = make(tr("&Open Video…"), {QKeySequence::Open}, &MainWindow::openFileDialog);
    importAct_ = make(tr("&Import Chapters XML…"), {QKeySequence(Qt::CTRL | Qt::Key_I)},
                      &MainWindow::importChaptersXmlDialog);
    saveXmlAct_ = make(tr("&Save Chapters XML…"), {QKeySequence::Save}, [this] { saveChaptersXml(); });
    exportAct_ = make(tr("&Export MKV with Chapters…"), {QKeySequence(Qt::CTRL | Qt::Key_E)}, &MainWindow::exportMkv);
    quitAct_ = make(tr("&Quit"), {QKeySequence(Qt::CTRL | Qt::Key_Q)}, &QWidget::close);

    undoAct_ = make(tr("&Undo"), {QKeySequence::Undo}, &MainWindow::undo);
    redoAct_ = make(tr("&Redo"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y)},
                    &MainWindow::redo);
    addAct_ = make(tr("&Add Chapter at Playhead"), {QKeySequence(Qt::Key_C), QKeySequence(Qt::Key_Insert)},
                   [this] { addChapterAt(basePosition()); });
    deleteAct_ = make(tr("&Delete Selected Chapter"), {QKeySequence(Qt::Key_Delete)}, [this] { deleteChapter(selected_); });
    renameAct_ = make(tr("Re&name Selected Chapter"), {QKeySequence(Qt::Key_F2), QKeySequence(Qt::Key_R)},
                      [this] { renameChapter(selected_); });
    moveAct_ = make(tr("&Move Selected Chapter to Playhead"), {QKeySequence(Qt::Key_U)}, &MainWindow::moveSelectedToPlayhead);
    clearAct_ = make(tr("Remove &All Chapters…"), {}, &MainWindow::clearAllChapters);
    snapAct_ = make(tr("S&nap Dragged Markers to Keyframes"), {QKeySequence(Qt::Key_K)}, [this](bool on) {
        timeline_->setSnapToKeyframes(on);
        snapCheck_->setChecked(on);
        settings_.setValue(QStringLiteral("snapToKeyframes"), on);
    });
    snapAct_->setCheckable(true);
    snapAct_->setChecked(settings_.value(QStringLiteral("snapToKeyframes"), false).toBool());

    playAct_ = make(tr("&Play / Pause"), {QKeySequence(Qt::Key_Space)}, &MainWindow::togglePause);
    fullscreenAct_ = make(tr("&Fullscreen"), {QKeySequence(Qt::Key_F11), QKeySequence(Qt::Key_F)},
                          &MainWindow::toggleFullscreen);
    exitFullscreenAct_ = make(tr("Exit Fullscreen"), {QKeySequence(Qt::Key_Escape)}, &MainWindow::toggleFullscreen);
    exitFullscreenAct_->setEnabled(false);

    fileDependentActions_ = {importAct_, saveXmlAct_, exportAct_, addAct_, deleteAct_, renameAct_, moveAct_,
                             clearAct_, playAct_};
}

void MainWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(openAct_);
    file->addAction(importAct_);
    file->addSeparator();
    file->addAction(saveXmlAct_);
    file->addAction(exportAct_);
    file->addSeparator();
    file->addAction(quitAct_);

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(undoAct_);
    edit->addAction(redoAct_);
    edit->addSeparator();
    edit->addAction(addAct_);
    edit->addAction(renameAct_);
    edit->addAction(moveAct_);
    edit->addAction(deleteAct_);
    edit->addSeparator();
    edit->addAction(clearAct_);
    edit->addSeparator();
    edit->addAction(snapAct_);

    QMenu* play = menuBar()->addMenu(tr("&Playback"));
    play->addAction(playAct_);
    auto addNav = [this, play](const QString& text, const QList<QKeySequence>& keys, auto slot) {
        auto* a = play->addAction(text, this, slot);
        a->setShortcuts(keys);
        fileDependentActions_.push_back(a);
        addAction(a);
    };
    addNav(tr("Next Frame"), {QKeySequence(Qt::Key_Right)}, [this] { stepFrame(1); });
    addNav(tr("Previous Frame"), {QKeySequence(Qt::Key_Left)}, [this] { stepFrame(-1); });
    addNav(tr("Next Keyframe"), {QKeySequence(Qt::Key_Up)}, [this] { jumpKeyframe(1); });
    addNav(tr("Previous Keyframe"), {QKeySequence(Qt::Key_Down)}, [this] { jumpKeyframe(-1); });
    play->addSeparator();
    addNav(tr("Forward 1 Second"), {QKeySequence(Qt::SHIFT | Qt::Key_Right)}, [this] { seekRelative(1.0); });
    addNav(tr("Back 1 Second"), {QKeySequence(Qt::SHIFT | Qt::Key_Left)}, [this] { seekRelative(-1.0); });
    addNav(tr("Forward 10 Seconds"), {QKeySequence(Qt::CTRL | Qt::Key_Right)}, [this] { seekRelative(10.0); });
    addNav(tr("Back 10 Seconds"), {QKeySequence(Qt::CTRL | Qt::Key_Left)}, [this] { seekRelative(-10.0); });
    play->addSeparator();
    addNav(tr("Next Chapter"), {QKeySequence(Qt::Key_PageUp)}, [this] { jumpChapter(1); });
    addNav(tr("Previous Chapter"), {QKeySequence(Qt::Key_PageDown)}, [this] { jumpChapter(-1); });
    addNav(tr("Go to Start"), {QKeySequence(Qt::Key_Home)}, [this] { seekTo(0.0, true); });
    addNav(tr("Go to End"), {QKeySequence(Qt::Key_End)}, [this] { seekTo(timelineEnd(), true); });
    play->addSeparator();
    addNav(tr("Mute"), {QKeySequence(Qt::Key_M)}, [this] { muteButton_->click(); });
    addNav(tr("Volume Up"), {QKeySequence(Qt::Key_0)}, [this] { volumeSlider_->setValue(volumeSlider_->value() + 5); });
    addNav(tr("Volume Down"), {QKeySequence(Qt::Key_9)}, [this] { volumeSlider_->setValue(volumeSlider_->value() - 5); });

    QMenu* view = menuBar()->addMenu(tr("&View"));
    view->addAction(fullscreenAct_);
    view->addSeparator();
    auto* zin = view->addAction(tr("Zoom Timeline In"), this, [this] { timeline_->zoomIn(); });
    zin->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::Key_Equal)});
    auto* zout = view->addAction(tr("Zoom Timeline Out"), this, [this] { timeline_->zoomOut(); });
    zout->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus));
    auto* zfit = view->addAction(tr("Fit Timeline"), this, [this] { timeline_->zoomToFit(); });
    zfit->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
    for (QAction* a : {zin, zout, zfit}) addAction(a);
    auto* panel = view->addAction(tr("Show Chapter Panel"));
    panel->setCheckable(true);
    panel->setChecked(true);
    connect(panel, &QAction::toggled, sidePanel_, &QWidget::setVisible);

    QMenu* settingsMenu = menuBar()->addMenu(tr("&Settings"));
    QMenu* hw = settingsMenu->addMenu(tr("Hardware Decoding"));
    hw->setToolTipsVisible(true);
    hwdecGroup_ = new QActionGroup(this);
    const QString currentHw = configuredHwdec();
    for (const HwdecMode& m : hwdecModes()) {
        if (m.mode.isEmpty()) {
            hw->addSeparator();
            continue;
        }
        QAction* a = hw->addAction(m.label);
        a->setToolTip(m.tip);
        a->setCheckable(true);
        a->setChecked(m.mode == currentHw);
        a->setData(m.mode);
        hwdecGroup_->addAction(a);
    }
    connect(hwdecGroup_, &QActionGroup::triggered, this, [this](QAction* a) { setHwdec(a->data().toString()); });
    settingsMenu->addAction(tr("Default Chapter Language…"), this, [this] {
        bool ok = false;
        const QString lang = QInputDialog::getText(
            this, tr("Default Chapter Language"),
            tr("ISO 639-2 language code used for new chapters\n(e.g. eng, ger, jpn, fre, spa):"), QLineEdit::Normal,
            chapterLanguage(), &ok);
        if (!ok) return;
        const QString clean = lang.trimmed().toLower();
        if (!QRegularExpression(QStringLiteral("^[a-z]{3}$")).match(clean).hasMatch()) {
            QMessageBox::warning(this, tr("Invalid Language"), tr("Please enter a three-letter ISO 639-2 code."));
            return;
        }
        settings_.setValue(QStringLiteral("chapterLanguage"), clean);
        refreshChapters();
    });

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    auto* keys = help->addAction(tr("Keyboard && Mouse Controls"), this, &MainWindow::showShortcuts);
    keys->setShortcut(QKeySequence::HelpContents);
    addAction(keys);
    help->addAction(tr("About"), this, &MainWindow::showAbout);
}

std::vector<MainWindow::HwdecMode> MainWindow::hwdecModes() {
    // Only modes that work with an embedded (OpenGL) player are offered. Plain "vulkan" would need
    // a Vulkan renderer, so Vulkan Video is used in copy-back mode.
    std::vector<HwdecMode> modes = {
        {QStringLiteral("auto-safe"), tr("Automatic (recommended)"),
         tr("Picks the best decoder for your GPU: VA-API on Intel/AMD, NVDEC on NVIDIA, D3D11/DXVA2 on Windows.")},
        {QStringLiteral("auto-copy-safe"), tr("Automatic, copy-back (most compatible)"),
         tr("Decodes on the GPU and copies frames back. Try this if Automatic shows artifacts or a black video.")},
        {QString(), QString(), QString()},
#if defined(Q_OS_WIN)
        {QStringLiteral("d3d11va-copy"), tr("Direct3D 11 (any GPU)"), tr("Windows native GPU decoding (copy-back).")},
#elif defined(Q_OS_MACOS)
        {QStringLiteral("videotoolbox"), tr("VideoToolbox"), tr("macOS native GPU decoding.")},
#else
        {QStringLiteral("vaapi"), tr("VA-API (Intel / AMD)"),
         tr("Native decoding on Intel and AMD Radeon GPUs via Mesa (zero-copy).")},
#endif
        {QStringLiteral("nvdec"), tr("NVDEC (NVIDIA)"), tr("NVIDIA's decoder (zero-copy).")},
        {QStringLiteral("vulkan-copy"), tr("Vulkan Video (AMD / Intel / NVIDIA)"),
         tr("Vulkan Video decoding on any GPU with a recent driver (e.g. RADV, ANV, NVIDIA), copy-back.")},
        {QString(), QString(), QString()},
        {QStringLiteral("no"), tr("Off (software decoding)"), tr("Decode on the CPU.")},
    };
    return modes;
}

QString MainWindow::configuredHwdec() const {
    const QString mode = settings_.value(QStringLiteral("hwdec"), QStringLiteral("auto-safe")).toString();
    for (const HwdecMode& m : hwdecModes()) {
        if (!m.mode.isEmpty() && m.mode == mode) return mode;
    }
    return QStringLiteral("auto-safe");
}

void MainWindow::buildUi() {
    video_ = new MpvWidget(configuredHwdec(), this);
    if (!video_->isValid()) {
        QMessageBox::critical(this, tr("mpv Error"), tr("Could not initialize libmpv. Video playback is unavailable."));
    }
    connect(video_, &MpvWidget::propertyChanged, this, &MainWindow::onMpvProperty);
    connect(video_, &MpvWidget::fileLoaded, this, &MainWindow::onFileLoaded);
    connect(video_, &MpvWidget::fileEnded, this, &MainWindow::onFileEnded);
    connect(video_, &MpvWidget::playbackRestarted, this, [this] {
        seekTarget_ = -1.0;
        updateTimeLabel();
    });
    connect(video_, &MpvWidget::clicked, this, &MainWindow::togglePause);
    connect(video_, &MpvWidget::doubleClicked, this, &MainWindow::toggleFullscreen);

    dropPage_ = buildDropPage();
    videoStack_ = new QStackedWidget(this);
    videoStack_->addWidget(dropPage_);
    videoStack_->addWidget(video_);
    videoStack_->setMinimumSize(320, 180);

    sidePanel_ = buildSidePanel();

    splitter_ = new QSplitter(Qt::Horizontal, this);
    splitter_->addWidget(videoStack_);
    splitter_->addWidget(sidePanel_);
    splitter_->setStretchFactor(0, 1);
    splitter_->setStretchFactor(1, 0);
    splitter_->setCollapsible(0, false);
    splitter_->setSizes({1100, 300});

    timeline_ = new TimelineWidget(this);
    timeline_->setSnapToKeyframes(snapAct_->isChecked());
    connect(timeline_, &TimelineWidget::seekRequested, this, &MainWindow::seekTo);
    connect(timeline_, &TimelineWidget::chapterSelected, this, [this](int i) { selectChapter(i, false); });
    connect(timeline_, &TimelineWidget::chapterDragging, this, [this](int, double t) {
        const bool onKeyframe = keyframes_ && std::binary_search(keyframes_->begin(), keyframes_->end(), t);
        seekTo(t, onKeyframe);
    });
    connect(timeline_, &TimelineWidget::chapterMoveRequested, this, &MainWindow::moveChapterTo);
    connect(timeline_, &TimelineWidget::addChapterRequested, this, &MainWindow::addChapterAt);
    connect(timeline_, &TimelineWidget::renameChapterRequested, this, &MainWindow::renameChapter);
    connect(timeline_, &TimelineWidget::deleteChapterRequested, this, &MainWindow::deleteChapter);

    transportBar_ = buildTransportBar();

    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(splitter_, 1);
    layout->addWidget(timeline_);
    layout->addWidget(transportBar_);
    setCentralWidget(central);

    // Status bar.
    videoInfoLabel_ = new QLabel(this);
    hwdecLabel_ = new QLabel(this);
    keyframeLabel_ = new QLabel(this);
    exportProgress_ = new QProgressBar(this);
    exportProgress_->setRange(0, 100);
    exportProgress_->setFixedWidth(220);
    exportProgress_->setFormat(tr("Exporting… %p%"));
    exportProgress_->hide();
    exportCancelButton_ = new QPushButton(tr("Cancel Export"), this);
    exportCancelButton_->hide();
    connect(exportCancelButton_, &QPushButton::clicked, this, [this] {
        exportCancel_ = true;
        exportCancelButton_->setEnabled(false);
    });
    statusBar()->addPermanentWidget(exportProgress_);
    statusBar()->addPermanentWidget(exportCancelButton_);
    statusBar()->addPermanentWidget(videoInfoLabel_);
    statusBar()->addPermanentWidget(hwdecLabel_);
    statusBar()->addPermanentWidget(keyframeLabel_);
}

QWidget* MainWindow::buildDropPage() {
    auto* page = new QWidget(this);
    page->setObjectName(QStringLiteral("dropPage"));
    page->setStyleSheet(QStringLiteral(
        "#dropPage { background: #141414; }"
        "#dropBox { border: 2px dashed #4a4a4a; border-radius: 12px; background: #1b1b1b; }"));
    auto* outer = new QVBoxLayout(page);
    auto* box = new QWidget(page);
    box->setObjectName(QStringLiteral("dropBox"));
    box->setMaximumSize(560, 320);
    auto* v = new QVBoxLayout(box);
    v->setSpacing(14);
    auto* icon = new QLabel(box);
    icon->setPixmap(appIcon().pixmap(72, 72));
    icon->setAlignment(Qt::AlignCenter);
    auto* title = new QLabel(tr("<h2>Drop a video file here</h2>"), box);
    title->setAlignment(Qt::AlignCenter);
    auto* sub = new QLabel(tr("MKV, MP4, WebM, … — chapters already in the file are loaded automatically.<br>"
                              "You can also drop a chapters XML file to import it."),
                           box);
    sub->setAlignment(Qt::AlignCenter);
    sub->setWordWrap(true);
    sub->setStyleSheet(QStringLiteral("color: #9a9a9a;"));
    auto* open = new QPushButton(tr("Open Video…"), box);
    open->setMinimumHeight(34);
    open->setDefault(true);
    connect(open, &QPushButton::clicked, this, &MainWindow::openFileDialog);
    v->addStretch();
    v->addWidget(icon);
    v->addWidget(title);
    v->addWidget(sub);
    v->addWidget(open, 0, Qt::AlignHCenter);
    v->addStretch();
    outer->addStretch();
    outer->addWidget(box, 0, Qt::AlignCenter);
    outer->addStretch();
    return page;
}

QWidget* MainWindow::buildSidePanel() {
    auto* panel = new QWidget(this);
    panel->setMinimumWidth(240);
    auto* v = new QVBoxLayout(panel);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(6);

    chapterHeader_ = new QLabel(panel);
    chapterHeader_->setStyleSheet(QStringLiteral("font-weight: bold; padding: 2px 4px;"));
    v->addWidget(chapterHeader_);

    model_ = new ChapterListModel(this);
    // Queued: the model is rebuilt after the edit, which must not happen inside the editor commit.
    connect(model_, &ChapterListModel::titleEdited, this,
            [this](int row, const QString& title) {
                if (manager_.renameChapter(row, toUtf8(title))) {
                    refreshChapters();
                    statusBar()->showMessage(tr("Renamed chapter %1.").arg(row + 1), 3000);
                }
            },
            Qt::QueuedConnection);

    list_ = new QListView(panel);
    list_->setModel(model_);
    list_->setItemDelegate(new ChapterCardDelegate(list_));
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setMouseTracking(true);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->setStyleSheet(QStringLiteral("QListView { background: #1e1e1e; border: none; }"));
    connect(list_->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& current) {
                if (syncingSelection_ || !current.isValid()) return;
                selectChapter(current.row(), true);
            });
    connect(list_, &QListView::clicked, this, [this](const QModelIndex& index) {
        if (index.isValid()) selectChapter(index.row(), true);
    });
    connect(list_, &QListView::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex index = list_->indexAt(pos);
        if (!index.isValid()) return;
        selectChapter(index.row(), true);
        QMenu menu(this);
        menu.addAction(renameAct_);
        menu.addAction(moveAct_);
        menu.addAction(deleteAct_);
        menu.exec(list_->viewport()->mapToGlobal(pos));
    });
    v->addWidget(list_, 1);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(4);
    auto addButton = [&](IconKind kind, QAction* action, const QString& tip) {
        auto* b = makeToolButton(makeIcon(kind), tip, panel);
        connect(b, &QToolButton::clicked, action, &QAction::trigger);
        connect(action, &QAction::changed, b, [b, action] { b->setEnabled(action->isEnabled()); });
        b->setEnabled(action->isEnabled());
        buttons->addWidget(b);
    };
    addButton(IconKind::Add, addAct_, tr("Add chapter at playhead (C / Insert)"));
    addButton(IconKind::Remove, deleteAct_, tr("Delete selected chapter (Delete)"));
    addButton(IconKind::Rename, renameAct_, tr("Rename selected chapter (F2 / R)"));
    addButton(IconKind::MoveHere, moveAct_, tr("Move selected chapter to playhead (U)"));
    buttons->addStretch();
    v->addLayout(buttons);
    return panel;
}

QWidget* MainWindow::buildTransportBar() {
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("transport"));
    bar->setStyleSheet(QStringLiteral("#transport { background: #202020; border-top: 1px solid #2c2c2c; }"));
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(8, 4, 8, 4);
    h->setSpacing(2);

    auto add = [&](IconKind kind, const QString& tip, auto slot) {
        auto* b = makeToolButton(makeIcon(kind), tip, bar);
        connect(b, &QToolButton::clicked, this, slot);
        h->addWidget(b);
        return b;
    };
    add(IconKind::ChapterPrev, tr("Previous chapter (Page Down)"), [this] { jumpChapter(-1); });
    add(IconKind::KeyframePrev, tr("Previous keyframe (Down)"), [this] { jumpKeyframe(-1); });
    add(IconKind::FramePrev, tr("Previous frame (Left)"), [this] { stepFrame(-1); });
    playButton_ = add(IconKind::Play, tr("Play / Pause (Space)"), &MainWindow::togglePause);
    playButton_->setIconSize(QSize(26, 26));
    add(IconKind::FrameNext, tr("Next frame (Right)"), [this] { stepFrame(1); });
    add(IconKind::KeyframeNext, tr("Next keyframe (Up)"), [this] { jumpKeyframe(1); });
    add(IconKind::ChapterNext, tr("Next chapter (Page Up)"), [this] { jumpChapter(1); });

    timeLabel_ = new QLabel(bar);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    timeLabel_->setFont(mono);
    timeLabel_->setMinimumWidth(
        QFontMetrics(mono).horizontalAdvance(QStringLiteral("00:00:00.000 / 00:00:00.000  #000000  ch.000")) + 24);
    timeLabel_->setContentsMargins(12, 0, 12, 0);
    h->addWidget(timeLabel_);

    auto* addChapter = new QPushButton(makeIcon(IconKind::Add), tr("Add Chapter"), bar);
    addChapter->setToolTip(tr("Add a chapter at the current frame (C / Insert)"));
    addChapter->setFocusPolicy(Qt::NoFocus);
    connect(addChapter, &QPushButton::clicked, addAct_, &QAction::trigger);
    connect(addAct_, &QAction::changed, addChapter, [addChapter, this] { addChapter->setEnabled(addAct_->isEnabled()); });
    h->addWidget(addChapter);

    snapCheck_ = new QCheckBox(tr("Snap to keyframes"), bar);
    snapCheck_->setToolTip(tr("Snap chapter markers dragged on the timeline to the nearest keyframe (K).\n"
                              "Hold Shift while dragging to invert. Use Up/Down to step between keyframes."));
    snapCheck_->setFocusPolicy(Qt::NoFocus);
    snapCheck_->setChecked(snapAct_->isChecked());
    connect(snapCheck_, &QCheckBox::toggled, this, [this](bool on) {
        if (snapAct_->isChecked() != on) snapAct_->trigger();
    });
    h->addSpacing(8);
    h->addWidget(snapCheck_);
    h->addStretch();

    audioCombo_ = new QComboBox(bar);
    audioCombo_->setToolTip(tr("Audio track"));
    audioCombo_->setFocusPolicy(Qt::NoFocus);
    audioCombo_->setMinimumContentsLength(10);
    audioCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    connect(audioCombo_, &QComboBox::activated, this, [this](int i) {
        video_->setPropertyString("aid", audioCombo_->itemData(i).toString());
    });
    subCombo_ = new QComboBox(bar);
    subCombo_->setToolTip(tr("Subtitle track"));
    subCombo_->setFocusPolicy(Qt::NoFocus);
    subCombo_->setMinimumContentsLength(10);
    subCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    connect(subCombo_, &QComboBox::activated, this, [this](int i) {
        video_->setPropertyString("sid", subCombo_->itemData(i).toString());
    });
    auto* audioIcon = new QLabel(bar);
    audioIcon->setPixmap(makeIcon(IconKind::Audio).pixmap(18, 18));
    auto* subIcon = new QLabel(bar);
    subIcon->setPixmap(makeIcon(IconKind::Subtitles).pixmap(18, 18));
    h->addWidget(audioIcon);
    h->addWidget(audioCombo_);
    h->addSpacing(6);
    h->addWidget(subIcon);
    h->addWidget(subCombo_);
    h->addSpacing(10);

    muteButton_ = makeToolButton(makeIcon(IconKind::Volume), tr("Mute (M)"), bar);
    muteButton_->setCheckable(true);
    connect(muteButton_, &QToolButton::toggled, this, [this](bool muted) {
        video_->setPropertyFlag("mute", muted);
        muteButton_->setIcon(makeIcon(muted ? IconKind::Muted : IconKind::Volume));
    });
    h->addWidget(muteButton_);
    volumeSlider_ = new QSlider(Qt::Horizontal, bar);
    volumeSlider_->setRange(0, 130);
    volumeSlider_->setFixedWidth(100);
    volumeSlider_->setFocusPolicy(Qt::NoFocus);
    volumeSlider_->setToolTip(tr("Volume (9 / 0)"));
    connect(volumeSlider_, &QSlider::valueChanged, this, [this](int v) {
        video_->setPropertyDouble("volume", v);
        settings_.setValue(QStringLiteral("volume"), v);
    });
    volumeSlider_->setValue(settings_.value(QStringLiteral("volume"), 100).toInt());
    h->addWidget(volumeSlider_);
    h->addSpacing(12);

    auto* saveXml = new QPushButton(makeIcon(IconKind::SaveXml), tr("Save XML…"), bar);
    saveXml->setToolTip(tr("Save chapters as Matroska XML for MKVToolNix GUI (Ctrl+S)"));
    saveXml->setFocusPolicy(Qt::NoFocus);
    connect(saveXml, &QPushButton::clicked, saveXmlAct_, &QAction::trigger);
    connect(saveXmlAct_, &QAction::changed, saveXml, [saveXml, this] { saveXml->setEnabled(saveXmlAct_->isEnabled()); });
    auto* exportMkv = new QPushButton(makeIcon(IconKind::Export), tr("Export MKV…"), bar);
    exportMkv->setToolTip(tr("Write a new MKV file with these chapters (Ctrl+E). The opened file is never modified."));
    exportMkv->setFocusPolicy(Qt::NoFocus);
    exportMkv->setObjectName(QStringLiteral("primary"));
    connect(exportMkv, &QPushButton::clicked, exportAct_, &QAction::trigger);
    connect(exportAct_, &QAction::changed, exportMkv, [exportMkv, this] { exportMkv->setEnabled(exportAct_->isEnabled()); });
    h->addWidget(saveXml);
    h->addWidget(exportMkv);
    return bar;
}

// ---------------------------------------------------------------------------------------------
// File handling

void MainWindow::openFileDialog() {
    QStringList patterns;
    for (const QString& ext : kVideoExtensions) patterns << QStringLiteral("*.") + ext;
    const QString dir = settings_.value(QStringLiteral("lastDir"), QDir::homePath()).toString();
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Open Video"), dir,
        tr("Video files (%1);;Matroska (*.mkv *.mk3d *.webm);;All files (*)").arg(patterns.join(QLatin1Char(' '))));
    if (!path.isEmpty()) openFile(path);
}

void MainWindow::openFile(const QString& path) {
    const QFileInfo info(path);
    if (!info.isFile()) {
        QMessageBox::warning(this, tr("Open Video"), tr("File not found:\n%1").arg(path));
        return;
    }
    if (exporting_) {
        QMessageBox::information(this, tr("Export Running"), tr("Please wait for the current export to finish."));
        return;
    }
    if (!confirmDiscardChanges()) return;

    cancelKeyframeScan();
    filePath_ = info.absoluteFilePath();
    settings_.setValue(QStringLiteral("lastDir"), info.absolutePath());
    fileReady_ = false;
    duration_ = 0.0;
    mediaStart_ = 0.0;
    position_ = 0.0;
    seekTarget_ = -1.0;
    frameNumber_ = -1;
    eofReached_ = false;
    selected_ = -1;
    manager_.replaceAll({}, false);
    savedRevision_ = manager_.revision();
    keyframes_.reset();
    timeline_->setKeyframes(nullptr);
    timeline_->setDuration(0.0);
    refreshChapters();

    videoStack_->setCurrentWidget(video_);
    video_->loadFile(filePath_);
    startKeyframeScan();
    statusBar()->showMessage(tr("Loading %1…").arg(info.fileName()));
    updateWindowTitle();
}

bool MainWindow::confirmDiscardChanges() {
    if (!hasUnsavedChanges()) return true;
    QMessageBox box(QMessageBox::Warning, tr("Unsaved Chapters"),
                    tr("The chapters of \"%1\" have unsaved changes.").arg(QFileInfo(filePath_).fileName()),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    box.setInformativeText(tr("Save them as a chapters XML file before continuing?"));
    box.button(QMessageBox::Save)->setText(tr("Save XML…"));
    box.setDefaultButton(QMessageBox::Save);
    switch (box.exec()) {
        case QMessageBox::Save:
            return saveChaptersXml();
        case QMessageBox::Discard:
            return true;
        default:
            return false;
    }
}

void MainWindow::loadExistingChapters() {
    std::vector<Chapter> chapters;
    bool loaded = false;

    // mkvextract preserves chapter languages; mpv only exposes titles and times.
    if (mkvextract_ && isMatroska(filePath_)) {
        const std::filesystem::path tmp = makeTempFilePath("chapter_editor_extract_", ".xml");
        const std::string tmpUtf8 = pathToUtf8(tmp);
        const ProcessResult res = runProcess({*mkvextract_, toUtf8(filePath_), "chapters", tmpUtf8}, true);
        std::error_code ec;
        if (res.launched && res.exitCode <= 1) {
            if (std::filesystem::exists(tmp, ec) && std::filesystem::file_size(tmp, ec) > 0) {
                int count = 0;
                std::string err;
                loaded = loadXML(chapters, tmpUtf8, count, err);
            } else {
                loaded = true;  // File has no chapters.
            }
        }
        std::filesystem::remove(tmp, ec);
    }

    if (!loaded) {
        chapters.clear();
        const QVariantList list = video_->propertyNode("chapter-list").toList();
        for (const QVariant& entry : list) {
            const QVariantMap m = entry.toMap();
            std::string title = toUtf8(m.value(QStringLiteral("title")).toString());
            if (isGenericChapterTitle(title)) title.clear();
            chapters.push_back({m.value(QStringLiteral("time")).toDouble(), title, ""});
        }
    }

    manager_.replaceAll(std::move(chapters), false);
    savedRevision_ = manager_.revision();
}

QString MainWindow::defaultOutputPath(const QString& suffix) const {
    const QFileInfo info(filePath_);
    return info.absoluteDir().filePath(info.completeBaseName() + suffix);
}

QString MainWindow::chapterLanguage() const {
    return settings_.value(QStringLiteral("chapterLanguage"), QStringLiteral("eng")).toString();
}

QString MainWindow::askSavePath(const QString& title, const QString& suggested, const QString& filter,
                                const QString& suffix) {
    // Overwrite confirmation is done here so the "never touch the opened file" check comes first.
    QString path = QFileDialog::getSaveFileName(this, title, suggested, filter, nullptr, QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty()) return {};
    if (!path.endsWith(suffix, Qt::CaseInsensitive)) path += suffix;
    if (pathsReferToSameFile(toUtf8(path), toUtf8(filePath_))) {
        QMessageBox::critical(this, title,
                              tr("The opened video file is never overwritten.\nPlease choose a different file name."));
        return {};
    }
    if (QFileInfo::exists(path) &&
        QMessageBox::question(this, title, tr("\"%1\" already exists.\nDo you want to replace it?").arg(QFileInfo(path).fileName())) !=
            QMessageBox::Yes) {
        return {};
    }
    return path;
}

bool MainWindow::saveChaptersXml() {
    if (!fileReady_) return false;
    if (manager_.chapters().empty()) {
        QMessageBox::information(this, tr("Save Chapters XML"), tr("There are no chapters to save."));
        return false;
    }
    const QString path = askSavePath(tr("Save Chapters XML"), defaultOutputPath(QStringLiteral("_chapters.xml")),
                                     tr("Matroska chapters XML (*.xml)"), QStringLiteral(".xml"));
    if (path.isEmpty()) return false;
    std::string err;
    if (!exportXML(manager_.chapters(), toUtf8(path), toUtf8(chapterLanguage()), err)) {
        QMessageBox::critical(this, tr("Save Chapters XML"), fromUtf8(err));
        return false;
    }
    savedRevision_ = manager_.revision();
    updateWindowTitle();
    statusBar()->showMessage(tr("Saved %1 chapters to %2").arg(manager_.chapters().size()).arg(QFileInfo(path).fileName()),
                             5000);
    return true;
}

void MainWindow::exportMkv() {
    if (!fileReady_ || exporting_) return;
    if (!mkvmerge_) {
        QMessageBox::warning(this, tr("MKVToolNix Not Found"),
                             tr("Exporting requires <b>mkvmerge</b> from MKVToolNix.<br>"
                                "Install it from <a href=\"https://mkvtoolnix.download/\">mkvtoolnix.download</a> "
                                "and restart the editor.<br><br>You can still save a chapters XML file (Ctrl+S)."));
        return;
    }
    const QString path = askSavePath(tr("Export MKV with Chapters"), defaultOutputPath(QStringLiteral("_chaptered.mkv")),
                                     tr("Matroska video (*.mkv)"), QStringLiteral(".mkv"));
    if (path.isEmpty()) return;

    std::vector<std::string> cmd = {*mkvmerge_, "-o", toUtf8(path)};
    QString tempXml;
    if (!manager_.chapters().empty()) {
        tempXml = fromUtf8(pathToUtf8(makeTempFilePath("chapter_editor_export_", ".xml")));
        std::string err;
        if (!exportXML(manager_.chapters(), toUtf8(tempXml), toUtf8(chapterLanguage()), err)) {
            QMessageBox::critical(this, tr("Export MKV"), fromUtf8(err));
            return;
        }
        cmd.insert(cmd.end(), {"--chapters", toUtf8(tempXml)});
    }
    // Drop the source's own chapters; ours replace them.
    cmd.insert(cmd.end(), {"--no-chapters", toUtf8(filePath_)});

    exporting_ = true;
    exportCancel_ = false;
    exportProgress_->setValue(0);
    exportProgress_->show();
    exportCancelButton_->setEnabled(true);
    exportCancelButton_->show();
    updateActions();
    statusBar()->showMessage(tr("Exporting to %1…").arg(QFileInfo(path).fileName()));

    const uint64_t revision = manager_.revision();
    exportThread_ = std::thread([this, cmd, revision, path, tempXml] {
        std::string diagnostic;
        std::string lastLine;
        const ProcessResult result = runProcess(
            cmd, false,
            [&](const std::string& line, bool) {
                int pct = 0;
                if (parseProgressPercent(line, pct)) {
                    QMetaObject::invokeMethod(this, [this, pct] { exportProgress_->setValue(pct); }, Qt::QueuedConnection);
                    return;
                }
                lastLine = line;
                const QString l = fromUtf8(line).trimmed();
                if (l.startsWith(QLatin1String("Error"), Qt::CaseInsensitive) ||
                    l.startsWith(QLatin1String("Warning"), Qt::CaseInsensitive)) {
                    diagnostic += line + "\n";
                }
            },
            &exportCancel_);
        const QString detail = fromUtf8(diagnostic.empty() ? lastLine : diagnostic).trimmed();
        QMetaObject::invokeMethod(
            this, [this, result, detail, revision, path, tempXml] { onExportFinished(result, detail, revision, path, tempXml); },
            Qt::QueuedConnection);
    });
}

void MainWindow::onExportFinished(const ProcessResult& result, const QString& diagnostic, uint64_t revision,
                                  const QString& output, const QString& tempXml) {
    if (exportThread_.joinable()) exportThread_.join();
    exporting_ = false;
    exportProgress_->hide();
    exportCancelButton_->hide();
    if (!tempXml.isEmpty()) QFile::remove(tempXml);
    updateActions();

    const QString name = QFileInfo(output).fileName();
    if (result.cancelled) {
        QFile::remove(output);
        statusBar()->showMessage(tr("Export cancelled."), 5000);
        return;
    }
    if (!result.launched) {
        QMessageBox::critical(this, tr("Export Failed"), tr("Could not start mkvmerge."));
        return;
    }
    if (result.exitCode == 0 || result.exitCode == 1) {
        if (revision == manager_.revision()) {
            savedRevision_ = revision;
            updateWindowTitle();
        }
        statusBar()->showMessage(tr("Exported %1").arg(name), 8000);
        if (result.exitCode == 1) {
            QMessageBox::warning(this, tr("Export Finished with Warnings"),
                                 tr("\"%1\" was written, but mkvmerge reported warnings:\n\n%2").arg(name, diagnostic));
        } else {
            QMessageBox::information(this, tr("Export Complete"), tr("Chapters were written to:\n%1").arg(output));
        }
        return;
    }
    QFile::remove(output);
    QMessageBox::critical(this, tr("Export Failed"),
                          tr("mkvmerge failed (exit code %1):\n\n%2").arg(result.exitCode).arg(diagnostic));
}

void MainWindow::cancelExportAndWait() {
    if (!exportThread_.joinable()) return;
    exportCancel_ = true;
    exportThread_.join();
}

void MainWindow::importChaptersXmlDialog() {
    const QString dir = filePath_.isEmpty() ? settings_.value(QStringLiteral("lastDir")).toString()
                                            : QFileInfo(filePath_).absolutePath();
    const QString path = QFileDialog::getOpenFileName(this, tr("Import Chapters XML"), dir,
                                                      tr("Matroska chapters XML (*.xml);;All files (*)"));
    if (!path.isEmpty()) importChaptersXml(path);
}

void MainWindow::importChaptersXml(const QString& path) {
    if (!fileReady_) {
        QMessageBox::information(this, tr("Import Chapters"), tr("Please open a video first."));
        return;
    }
    std::vector<Chapter> loaded;
    int count = 0;
    std::string err;
    if (!loadXML(loaded, toUtf8(path), count, err)) {
        QMessageBox::critical(this, tr("Import Chapters"), fromUtf8(err));
        return;
    }
    if (loaded.empty()) {
        QMessageBox::information(this, tr("Import Chapters"), tr("No chapters found in \"%1\".").arg(QFileInfo(path).fileName()));
        return;
    }

    bool replace = true;
    if (!manager_.chapters().empty()) {
        QMessageBox box(QMessageBox::Question, tr("Import Chapters"),
                        tr("Found %1 chapters in \"%2\".").arg(loaded.size()).arg(QFileInfo(path).fileName()),
                        QMessageBox::NoButton, this);
        box.setInformativeText(tr("Replace the current chapters, or merge both lists?"));
        QPushButton* replaceBtn = box.addButton(tr("Replace"), QMessageBox::AcceptRole);
        QPushButton* mergeBtn = box.addButton(tr("Merge"), QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(replaceBtn);
        box.exec();
        if (box.clickedButton() == mergeBtn) replace = false;
        else if (box.clickedButton() != replaceBtn) return;
    }
    std::vector<Chapter> next = loaded;
    if (!replace) next.insert(next.end(), manager_.chapters().begin(), manager_.chapters().end());
    manager_.replaceAll(std::move(next), true);
    refreshChapters();
    statusBar()->showMessage(tr("Imported %1 chapters from %2").arg(loaded.size()).arg(QFileInfo(path).fileName()), 5000);
}

// ---------------------------------------------------------------------------------------------
// Chapter editing

void MainWindow::refreshChapters() {
    const auto& chapters = manager_.chapters();
    const double end = timelineEnd();
    const QString lang = chapterLanguage();
    std::vector<ChapterRow> rows;
    std::vector<double> starts;
    QStringList titles;
    rows.reserve(chapters.size());
    for (size_t i = 0; i < chapters.size(); ++i) {
        ChapterRow row;
        row.start = chapters[i].time;
        row.end = i + 1 < chapters.size() ? chapters[i + 1].time : std::max(end, row.start);
        row.title = fromUtf8(chapters[i].title);
        row.autoTitle = tr("Chapter %1").arg(i + 1);
        row.language = chapters[i].language.empty() ? lang : fromUtf8(chapters[i].language);
        starts.push_back(row.start);
        titles << (row.title.isEmpty() ? row.autoTitle : row.title);
        rows.push_back(std::move(row));
    }
    model_->setRows(std::move(rows));
    timeline_->setChapters(starts, titles);

    if (selected_ >= static_cast<int>(chapters.size())) selected_ = static_cast<int>(chapters.size()) - 1;
    syncingSelection_ = true;
    if (selected_ >= 0) {
        const QModelIndex idx = model_->index(selected_);
        list_->setCurrentIndex(idx);
        list_->scrollTo(idx);
    } else {
        list_->clearSelection();
    }
    syncingSelection_ = false;
    timeline_->setSelectedChapter(selected_);

    chapterHeader_->setText(tr("Chapters (%1)").arg(chapters.size()));
    updateWindowTitle();
    updateActions();
    updateTimeLabel();
}

void MainWindow::selectChapter(int index, bool seek) {
    if (index < 0 || static_cast<size_t>(index) >= manager_.chapters().size()) return;
    selected_ = index;
    syncingSelection_ = true;
    const QModelIndex idx = model_->index(index);
    if (list_->currentIndex() != idx) list_->setCurrentIndex(idx);
    list_->scrollTo(idx);
    syncingSelection_ = false;
    timeline_->setSelectedChapter(index);
    updateActions();
    if (seek) seekTo(manager_.chapters()[static_cast<size_t>(index)].time, true);
}

int MainWindow::indexOfChapterAt(double seconds) const {
    return manager_.findNearestChapterIndex(seconds, 0.001);
}

void MainWindow::addChapterAt(double seconds) {
    if (!fileReady_) return;
    if (!manager_.addChapter(seconds)) {
        statusBar()->showMessage(tr("A chapter already exists at %1.").arg(formatTime(seconds)), 4000);
        return;
    }
    selected_ = indexOfChapterAt(seconds);
    refreshChapters();
    statusBar()->showMessage(tr("Added chapter %1 at %2.").arg(selected_ + 1).arg(formatTime(seconds)), 3000);
}

void MainWindow::deleteChapter(int index) {
    if (index < 0 || static_cast<size_t>(index) >= manager_.chapters().size()) return;
    const double t = manager_.chapters()[static_cast<size_t>(index)].time;
    if (!manager_.removeChapterAt(index)) return;
    selected_ = std::min(index, static_cast<int>(manager_.chapters().size()) - 1);
    refreshChapters();
    statusBar()->showMessage(tr("Deleted chapter at %1 (Ctrl+Z to undo).").arg(formatTime(t)), 4000);
}

void MainWindow::renameChapter(int index) {
    if (index < 0 || static_cast<size_t>(index) >= manager_.chapters().size()) return;
    if (!sidePanel_->isVisible()) {
        // Panel hidden (e.g. fullscreen): fall back to a dialog.
        bool ok = false;
        const QString current = fromUtf8(manager_.chapters()[static_cast<size_t>(index)].title);
        const QString title = QInputDialog::getText(this, tr("Rename Chapter"), tr("Title of chapter %1:").arg(index + 1),
                                                    QLineEdit::Normal, current, &ok);
        if (ok && manager_.renameChapter(index, toUtf8(title))) refreshChapters();
        return;
    }
    selectChapter(index, false);
    list_->setFocus();
    list_->edit(model_->index(index));
}

void MainWindow::moveChapterTo(int index, double seconds) {
    if (index < 0 || static_cast<size_t>(index) >= manager_.chapters().size()) return;
    switch (manager_.moveChapter(index, seconds)) {
        case ChapterManager::MoveResult::Moved:
            selected_ = indexOfChapterAt(seconds);
            statusBar()->showMessage(tr("Moved chapter to %1.").arg(formatTime(seconds)), 3000);
            break;
        case ChapterManager::MoveResult::Collision:
            statusBar()->showMessage(tr("Another chapter already exists at %1.").arg(formatTime(seconds)), 4000);
            break;
        case ChapterManager::MoveResult::Unchanged:
        case ChapterManager::MoveResult::InvalidIndex:
            break;
    }
    refreshChapters();  // Also resets the timeline's drag preview.
    seekTo(seconds, true);
}

void MainWindow::moveSelectedToPlayhead() {
    if (selected_ < 0) {
        statusBar()->showMessage(tr("Select a chapter first."), 3000);
        return;
    }
    moveChapterTo(selected_, basePosition());
}

void MainWindow::clearAllChapters() {
    if (manager_.chapters().empty()) return;
    if (QMessageBox::question(this, tr("Remove All Chapters"),
                              tr("Remove all %1 chapters? (This can be undone with Ctrl+Z.)").arg(manager_.chapters().size())) !=
        QMessageBox::Yes) {
        return;
    }
    manager_.clearAll();
    selected_ = -1;
    refreshChapters();
}

void MainWindow::undo() {
    if (manager_.undo()) {
        refreshChapters();
        statusBar()->showMessage(tr("Undo."), 2000);
    }
}

void MainWindow::redo() {
    if (manager_.redo()) {
        refreshChapters();
        statusBar()->showMessage(tr("Redo."), 2000);
    }
}

// ---------------------------------------------------------------------------------------------
// Playback

double MainWindow::basePosition() const { return seekTarget_ >= 0.0 ? seekTarget_ : position_; }

void MainWindow::seekTo(double seconds, bool exact) {
    if (!fileReady_) return;
    seconds = std::clamp(seconds, 0.0, std::max(0.0, timelineEnd()));
    video_->command({QStringLiteral("seek"), QString::number(seconds, 'f', 6),
                     exact ? QStringLiteral("absolute+exact") : QStringLiteral("absolute+keyframes")});
    seekTarget_ = seconds;
    position_ = seconds;
    timeline_->setPosition(seconds);
    updateTimeLabel();
}

void MainWindow::seekRelative(double seconds) { seekTo(basePosition() + seconds, true); }

void MainWindow::togglePause() {
    if (!fileReady_) return;
    if (paused_ && eofReached_) seekTo(0.0, true);
    video_->setPropertyFlag("pause", !paused_);
}

void MainWindow::stepFrame(int direction) {
    if (!fileReady_) return;
    seekTarget_ = -1.0;
    video_->command({direction > 0 ? QStringLiteral("frame-step") : QStringLiteral("frame-back-step")});
}

void MainWindow::jumpKeyframe(int direction) {
    if (!fileReady_) return;
    const double pos = basePosition();
    if (keyframes_ && !keyframes_->empty()) {
        const auto& kf = *keyframes_;
        if (direction > 0) {
            auto it = std::upper_bound(kf.begin(), kf.end(), pos + kEpsilon);
            if (it != kf.end()) seekTo(*it, true);
        } else {
            auto it = std::lower_bound(kf.begin(), kf.end(), pos - kEpsilon);
            if (it != kf.begin()) seekTo(*(it - 1), true);
        }
        return;
    }
    // Index not ready yet: let mpv find a keyframe.
    video_->command({QStringLiteral("seek"), direction > 0 ? QStringLiteral("0.5") : QStringLiteral("-0.5"),
                     QStringLiteral("relative+keyframes")});
    statusBar()->showMessage(tr("Keyframe index is still being built; jumping approximately."), 2000);
}

void MainWindow::jumpChapter(int direction) {
    const auto& ch = manager_.chapters();
    if (!fileReady_ || ch.empty()) return;
    const double pos = basePosition();
    if (direction > 0) {
        for (size_t i = 0; i < ch.size(); ++i) {
            if (ch[i].time > pos + 0.01) {
                selectChapter(static_cast<int>(i), true);
                return;
            }
        }
    } else {
        for (size_t i = ch.size(); i-- > 0;) {
            if (ch[i].time < pos - 0.01) {
                selectChapter(static_cast<int>(i), true);
                return;
            }
        }
    }
}

void MainWindow::toggleFullscreen() {
    if (isFullScreen()) {
        showNormal();
        menuBar()->show();
        statusBar()->show();
        sidePanel_->setVisible(sidePanelWasVisible_);
        exitFullscreenAct_->setEnabled(false);
    } else {
        sidePanelWasVisible_ = sidePanel_->isVisible();
        menuBar()->hide();
        statusBar()->hide();
        sidePanel_->hide();
        showFullScreen();
        exitFullscreenAct_->setEnabled(true);
    }
}

// ---------------------------------------------------------------------------------------------
// mpv feedback

void MainWindow::onMpvProperty(const QString& name, const QVariant& value) {
    if (name == QLatin1String("time-pos")) {
        if (!value.isValid()) return;
        position_ = value.toDouble();
        if (seekTarget_ < 0.0) timeline_->setPosition(position_);
        updateTimeLabel();
    } else if (name == QLatin1String("duration")) {
        const double d = value.isValid() ? value.toDouble() : 0.0;
        if (std::abs(d - duration_) > 0.001) {
            duration_ = d;
            timeline_->setDuration(timelineEnd());
            refreshChapters();
        }
    } else if (name == QLatin1String("pause")) {
        paused_ = value.toBool();
        playButton_->setIcon(makeIcon(paused_ ? IconKind::Play : IconKind::Pause));
    } else if (name == QLatin1String("eof-reached")) {
        eofReached_ = value.toBool();
    } else if (name == QLatin1String("volume")) {
        if (!value.isValid()) return;
        const QSignalBlocker block(volumeSlider_);
        volumeSlider_->setValue(static_cast<int>(std::lround(value.toDouble())));
    } else if (name == QLatin1String("mute")) {
        const QSignalBlocker block(muteButton_);
        muteButton_->setChecked(value.toBool());
        muteButton_->setIcon(makeIcon(value.toBool() ? IconKind::Muted : IconKind::Volume));
    } else if (name == QLatin1String("track-list")) {
        updateTracks(value);
    } else if (name == QLatin1String("hwdec-current")) {
        const QString hw = value.toString();
        if (!fileReady_) {
            hwdecLabel_->clear();
        } else if (hw.isEmpty() || hw == QLatin1String("no")) {
            const QString wanted = configuredHwdec();
            if (wanted == QLatin1String("no")) {
                hwdecLabel_->setText(tr("SW decoding"));
                hwdecLabel_->setToolTip(tr("Software decoding (set under Settings → Hardware Decoding)."));
            } else {
                hwdecLabel_->setText(tr("SW decoding (%1 unavailable)").arg(wanted));
                hwdecLabel_->setToolTip(tr("The selected hardware decoder could not be used for this video, "
                                           "so the CPU decodes it.\nTry another mode under Settings → "
                                           "Hardware Decoding (e.g. Vulkan Video or copy-back)."));
            }
        } else {
            hwdecLabel_->setText(tr("HW: %1").arg(hw));
            hwdecLabel_->setToolTip(tr("Hardware decoding active (%1).").arg(hw));
        }
    } else if (name == QLatin1String("estimated-frame-number")) {
        frameNumber_ = value.isValid() ? value.toLongLong() : -1;
        updateTimeLabel();
    } else if (name == QLatin1String("container-fps")) {
        fps_ = value.toDouble();
        updateVideoInfo();
    } else if (name == QLatin1String("video-format")) {
        videoFormat_ = value.toString();
        updateVideoInfo();
    } else if (name == QLatin1String("width")) {
        videoWidth_ = value.toLongLong();
        updateVideoInfo();
    } else if (name == QLatin1String("height")) {
        videoHeight_ = value.toLongLong();
        updateVideoInfo();
    }
}

void MainWindow::onFileLoaded() {
    fileReady_ = true;
    mediaStart_ = std::max(0.0, video_->propertyDouble("demuxer-start-time", 0.0));
    duration_ = video_->propertyDouble("duration", duration_);
    loadExistingChapters();
    timeline_->setDuration(timelineEnd());
    selected_ = -1;
    refreshChapters();
    const QString name = QFileInfo(filePath_).fileName();
    const size_t n = manager_.chapters().size();
    statusBar()->showMessage(n > 0 ? tr("Loaded %1 — %2 existing chapters.").arg(name).arg(n)
                                   : tr("Loaded %1 — no chapters yet. Press C to add one.").arg(name),
                             6000);
    onMpvProperty(QStringLiteral("hwdec-current"), video_->propertyString("hwdec-current"));
}

void MainWindow::onFileEnded(bool error, const QString& message) {
    if (!error) return;
    if (!fileReady_) {
        cancelKeyframeScan();
        QMessageBox::critical(this, tr("Open Video"), tr("Could not open \"%1\":\n%2").arg(filePath_, message));
        filePath_.clear();
        videoStack_->setCurrentWidget(dropPage_);
        keyframeLabel_->clear();
        refreshChapters();
    } else {
        statusBar()->showMessage(tr("Playback error: %1").arg(message), 6000);
    }
}

void MainWindow::updateTracks(const QVariant& trackList) {
    const QSignalBlocker b1(audioCombo_);
    const QSignalBlocker b2(subCombo_);
    audioCombo_->clear();
    subCombo_->clear();
    subCombo_->addItem(tr("No subtitles"), QStringLiteral("no"));
    int audioSel = -1;
    int subSel = 0;
    for (const QVariant& entry : trackList.toList()) {
        const QVariantMap t = entry.toMap();
        const QString type = t.value(QStringLiteral("type")).toString();
        const QString id = t.value(QStringLiteral("id")).toString();
        QStringList parts;
        const QString lang = t.value(QStringLiteral("lang")).toString();
        const QString title = t.value(QStringLiteral("title")).toString();
        if (!lang.isEmpty()) parts << lang;
        if (!title.isEmpty()) parts << title;
        const QString codec = t.value(QStringLiteral("codec")).toString();
        QString label = QStringLiteral("#%1 %2").arg(id, parts.join(QStringLiteral(" · ")));
        if (!codec.isEmpty()) label += QStringLiteral(" (%1)").arg(codec);
        const bool selected = t.value(QStringLiteral("selected")).toBool();
        if (type == QLatin1String("audio")) {
            audioCombo_->addItem(label.trimmed(), id);
            if (selected) audioSel = audioCombo_->count() - 1;
        } else if (type == QLatin1String("sub")) {
            subCombo_->addItem(label.trimmed(), id);
            if (selected) subSel = subCombo_->count() - 1;
        }
    }
    if (audioCombo_->count() == 0) audioCombo_->addItem(tr("No audio"), QStringLiteral("no"));
    audioCombo_->setCurrentIndex(std::max(0, audioSel));
    subCombo_->setCurrentIndex(subSel);
    audioCombo_->setEnabled(audioCombo_->count() > 1 || audioSel >= 0);
    subCombo_->setEnabled(subCombo_->count() > 1);
}

void MainWindow::updateTimeLabel() {
    if (!fileReady_) {
        timeLabel_->setText(QStringLiteral("--:--:--.--- / --:--:--.---"));
        return;
    }
    QString text = formatTime(basePosition()) + QStringLiteral(" / ") + formatTime(timelineEnd());
    if (frameNumber_ >= 0) text += QStringLiteral("  #%1").arg(frameNumber_);
    const int active = manager_.findActiveChapterIndex(basePosition());
    QString tip = tr("Position / duration, frame number (#) and current chapter");
    if (active >= 0) {
        const QString title = fromUtf8(manager_.displayTitle(static_cast<size_t>(active)));
        tip = tr("Current chapter: %1 \"%2\"").arg(active + 1).arg(title);
        text += tr("  ch.%1").arg(active + 1);
    }
    timeLabel_->setText(text);
    timeLabel_->setToolTip(tip);
}

void MainWindow::updateVideoInfo() {
    QStringList parts;
    if (!videoFormat_.isEmpty()) parts << videoFormat_.toUpper();
    if (videoWidth_ > 0 && videoHeight_ > 0) parts << QStringLiteral("%1×%2").arg(videoWidth_).arg(videoHeight_);
    if (fps_ > 0.0) parts << tr("%1 fps").arg(QString::number(fps_, 'f', 3));
    videoInfoLabel_->setText(parts.join(QStringLiteral("  ")));
}

// ---------------------------------------------------------------------------------------------
// Keyframes

void MainWindow::startKeyframeScan() {
    cancelKeyframeScan();
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    keyframeCancel_ = cancel;
    const uint64_t generation = ++keyframeGeneration_;
    keyframeLabel_->setText(tr("Keyframes: indexing…"));
    const std::string path = toUtf8(filePath_);

    keyframeThread_ = std::thread([this, cancel, generation, path] {
        KeyframeScanResult result = scanKeyframes(path, [this, cancel, generation](int pct) {
            if (cancel->load()) return false;
            QMetaObject::invokeMethod(
                this,
                [this, generation, pct] {
                    if (generation == keyframeGeneration_) keyframeLabel_->setText(tr("Keyframes: indexing %1%").arg(pct));
                },
                Qt::QueuedConnection);
            return true;
        });
        if (cancel->load() || result.cancelled) return;
        auto shared = std::make_shared<const std::vector<double>>(std::move(result.times));
        const bool fromIndex = result.fromIndex;
        const QString error = fromUtf8(result.error);
        QMetaObject::invokeMethod(
            this,
            [this, generation, shared, fromIndex, error] {
                if (generation != keyframeGeneration_) return;
                if (shared->empty()) {
                    keyframes_.reset();
                    keyframeLabel_->setText(tr("Keyframes: unavailable"));
                    keyframeLabel_->setToolTip(error);
                    return;
                }
                keyframes_ = shared;
                timeline_->setKeyframes(shared);
                keyframeLabel_->setText(tr("Keyframes: %1").arg(shared->size()));
                keyframeLabel_->setToolTip(fromIndex ? tr("Read from the container index.")
                                                     : tr("Found by scanning the whole file."));
            },
            Qt::QueuedConnection);
    });
}

void MainWindow::cancelKeyframeScan() {
    if (keyframeCancel_) keyframeCancel_->store(true);
    if (keyframeThread_.joinable()) keyframeThread_.join();
    keyframeCancel_.reset();
}

// ---------------------------------------------------------------------------------------------
// Misc

void MainWindow::updateWindowTitle() {
    if (filePath_.isEmpty()) {
        setWindowTitle(tr("MKV Chapter Editor"));
        return;
    }
    setWindowTitle(QStringLiteral("%1%2 — %3")
                       .arg(QFileInfo(filePath_).fileName(), hasUnsavedChanges() ? QStringLiteral(" *") : QString(),
                            tr("MKV Chapter Editor")));
}

void MainWindow::updateActions() {
    for (QAction* a : fileDependentActions_) a->setEnabled(fileReady_);
    const bool hasChapters = !manager_.chapters().empty();
    const bool hasSelection = selected_ >= 0;
    saveXmlAct_->setEnabled(fileReady_ && hasChapters);
    exportAct_->setEnabled(fileReady_ && !exporting_);
    openAct_->setEnabled(!exporting_);
    deleteAct_->setEnabled(fileReady_ && hasSelection);
    renameAct_->setEnabled(fileReady_ && hasSelection);
    moveAct_->setEnabled(fileReady_ && hasSelection);
    clearAct_->setEnabled(fileReady_ && hasChapters);
    undoAct_->setEnabled(manager_.canUndo());
    redoAct_->setEnabled(manager_.canRedo());
}

void MainWindow::setHwdec(const QString& mode) {
    settings_.setValue(QStringLiteral("hwdec"), mode);
    video_->setPropertyString("hwdec", mode);
    statusBar()->showMessage(tr("Hardware decoding set to \"%1\".").arg(mode), 3000);
}

void MainWindow::showShortcuts() {
    const QString html = tr(
        "<h3>Keyboard</h3><table cellspacing='6'>"
        "<tr><td><b>Space</b></td><td>Play / pause</td></tr>"
        "<tr><td><b>Left / Right</b></td><td>Previous / next frame</td></tr>"
        "<tr><td><b>Down / Up</b></td><td>Previous / next keyframe</td></tr>"
        "<tr><td><b>Shift+Left / Right</b></td><td>Back / forward 1 second</td></tr>"
        "<tr><td><b>Ctrl+Left / Right</b></td><td>Back / forward 10 seconds</td></tr>"
        "<tr><td><b>Page Down / Page Up</b></td><td>Previous / next chapter</td></tr>"
        "<tr><td><b>Home / End</b></td><td>Start / end of video</td></tr>"
        "<tr><td><b>C / Insert</b></td><td>Add chapter at the current frame</td></tr>"
        "<tr><td><b>Delete</b></td><td>Delete selected chapter</td></tr>"
        "<tr><td><b>F2 / R</b></td><td>Rename selected chapter</td></tr>"
        "<tr><td><b>U</b></td><td>Move selected chapter to the current frame</td></tr>"
        "<tr><td><b>K</b></td><td>Toggle snapping to keyframes</td></tr>"
        "<tr><td><b>Ctrl+Z / Ctrl+Shift+Z</b></td><td>Undo / redo</td></tr>"
        "<tr><td><b>Ctrl+S</b></td><td>Save chapters XML</td></tr>"
        "<tr><td><b>Ctrl+E</b></td><td>Export new MKV with chapters</td></tr>"
        "<tr><td><b>Ctrl+I</b></td><td>Import chapters XML</td></tr>"
        "<tr><td><b>M / 9 / 0</b></td><td>Mute / volume down / up</td></tr>"
        "<tr><td><b>F / F11</b></td><td>Fullscreen (Esc leaves)</td></tr>"
        "<tr><td><b>Ctrl+Plus / Minus / 0</b></td><td>Zoom timeline in / out / fit</td></tr>"
        "</table>"
        "<h3>Mouse</h3><table cellspacing='6'>"
        "<tr><td><b>Click / drag timeline</b></td><td>Seek / scrub</td></tr>"
        "<tr><td><b>Drag a chapter marker</b></td><td>Move chapter (Shift inverts keyframe snapping)</td></tr>"
        "<tr><td><b>Wheel on timeline</b></td><td>Zoom (Shift+wheel or middle-drag pans)</td></tr>"
        "<tr><td><b>Right-click timeline</b></td><td>Add / rename / delete chapter</td></tr>"
        "<tr><td><b>Click / double-click video</b></td><td>Play-pause / fullscreen</td></tr>"
        "<tr><td><b>Double-click chapter card</b></td><td>Rename</td></tr>"
        "<tr><td><b>Drop a file on the window</b></td><td>Open video / import chapters XML</td></tr>"
        "</table>");
    QMessageBox box(QMessageBox::NoIcon, tr("Keyboard & Mouse Controls"), html, QMessageBox::Ok, this);
    box.exec();
}

void MainWindow::showAbout() {
    const unsigned long mpvApi = mpv_client_api_version();
    QMessageBox::about(
        this, tr("About MKV Chapter Editor"),
        tr("<h3>MKV Chapter Editor %1</h3>"
           "<p>Edit Matroska chapters visually, export them as MKVToolNix-compatible XML or write a new MKV file.</p>"
           "<p>Video: libmpv (client API %2.%3) • GUI: Qt %4<br>"
           "mkvmerge: %5<br>mkvextract: %6</p>"
           "<p>Licensed under the MIT License. Uses <a href='https://mpv.io'>mpv</a> and "
           "<a href='https://mkvtoolnix.download'>MKVToolNix</a>.</p>")
            .arg(QString::fromLatin1(kAppVersion))
            .arg(mpvApi >> 16)
            .arg(mpvApi & 0xFFFF)
            .arg(QString::fromLatin1(qVersion()))
            .arg(mkvmerge_ ? fromUtf8(*mkvmerge_) : tr("not found"))
            .arg(mkvextract_ ? fromUtf8(*mkvextract_) : tr("not found")));
}

// ---------------------------------------------------------------------------------------------
// Window events

void MainWindow::closeEvent(QCloseEvent* event) {
    if (exporting_) {
        if (QMessageBox::question(this, tr("Export Running"), tr("An export is still running. Cancel it and quit?")) !=
            QMessageBox::Yes) {
            event->ignore();
            return;
        }
        cancelExportAndWait();
    }
    if (!confirmDiscardChanges()) {
        event->ignore();
        return;
    }
    if (!isFullScreen()) settings_.setValue(QStringLiteral("window/geometry"), saveGeometry());
    settings_.setValue(QStringLiteral("window/splitter"), splitter_->saveState());
    cancelKeyframeScan();
    event->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        for (const QUrl& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) {
                event->acceptProposedAction();
                return;
            }
        }
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    for (const QUrl& url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) continue;
        const QString path = url.toLocalFile();
        event->acceptProposedAction();
        if (QFileInfo(path).suffix().compare(QLatin1String("xml"), Qt::CaseInsensitive) == 0) {
            // Defer so the drag source isn't blocked by dialogs.
            QMetaObject::invokeMethod(this, [this, path] { importChaptersXml(path); }, Qt::QueuedConnection);
        } else {
            QMetaObject::invokeMethod(this, [this, path] { openFile(path); }, Qt::QueuedConnection);
        }
        return;
    }
}
