#ifndef CHAPTER_EDITOR_MAINWINDOW_HPP
#define CHAPTER_EDITOR_MAINWINDOW_HPP

#include "chapters.hpp"
#include "process.hpp"

#include <QMainWindow>
#include <QSettings>

#include <atomic>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

class ChapterListModel;
class MpvWidget;
class TimelineWidget;
class QAction;
class QActionGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QListView;
class QProgressBar;
class QPushButton;
class QSlider;
class QSplitter;
class QStackedWidget;
class QToolButton;

constexpr const char* kAppVersion = "3.0";

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    void openFile(const QString& path);

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    // UI construction
    void buildUi();
    void buildActions();
    void buildMenus();
    QWidget* buildDropPage();
    QWidget* buildSidePanel();
    QWidget* buildTransportBar();

    // File handling
    void openFileDialog();
    bool confirmDiscardChanges();
    void loadExistingChapters();
    QString askSavePath(const QString& title, const QString& suggested, const QString& filter, const QString& suffix);
    bool saveChaptersXml();
    void exportMkv();
    void importChaptersXmlDialog();
    void importChaptersXml(const QString& path);
    void onExportFinished(const ProcessResult& result, const QString& diagnostic, uint64_t revision,
                          const QString& output, const QString& tempXml);
    void cancelExportAndWait();

    // Chapter editing
    void refreshChapters();
    void selectChapter(int index, bool seek);
    void addChapterAt(double seconds);
    void deleteChapter(int index);
    void renameChapter(int index);
    void moveChapterTo(int index, double seconds);
    void moveSelectedToPlayhead();
    void clearAllChapters();
    void undo();
    void redo();
    int indexOfChapterAt(double seconds) const;

    // Playback
    void seekTo(double seconds, bool exact);
    void seekRelative(double seconds);
    void togglePause();
    void stepFrame(int direction);
    void jumpKeyframe(int direction);
    void jumpChapter(int direction);
    double basePosition() const;
    void toggleFullscreen();

    // mpv feedback
    void onMpvProperty(const QString& name, const QVariant& value);
    void onFileLoaded();
    void onFileEnded(bool error, const QString& message);
    void updateTracks(const QVariant& trackList);
    void updateTimeLabel();
    void updateVideoInfo();

    // Keyframes
    void startKeyframeScan();
    void cancelKeyframeScan();

    void updateWindowTitle();
    void updateActions();
    bool hasUnsavedChanges() const { return fileReady_ && manager_.revision() != savedRevision_; }
    double timelineEnd() const { return mediaStart_ + duration_; }
    QString defaultOutputPath(const QString& suffix) const;
    QString chapterLanguage() const;
    struct HwdecMode {
        QString mode;  // Empty = menu separator.
        QString label;
        QString tip;
    };
    static std::vector<HwdecMode> hwdecModes();
    QString configuredHwdec() const;
    void setHwdec(const QString& mode);
    void showShortcuts();
    void showAbout();

    QSettings settings_;

    // Widgets
    MpvWidget* video_ = nullptr;
    QStackedWidget* videoStack_ = nullptr;
    QWidget* dropPage_ = nullptr;
    QWidget* sidePanel_ = nullptr;
    QSplitter* splitter_ = nullptr;
    TimelineWidget* timeline_ = nullptr;
    QWidget* transportBar_ = nullptr;
    QListView* list_ = nullptr;
    ChapterListModel* model_ = nullptr;
    QLabel* chapterHeader_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QLabel* videoInfoLabel_ = nullptr;
    QLabel* hwdecLabel_ = nullptr;
    QLabel* keyframeLabel_ = nullptr;
    QToolButton* playButton_ = nullptr;
    QToolButton* muteButton_ = nullptr;
    QSlider* volumeSlider_ = nullptr;
    QComboBox* audioCombo_ = nullptr;
    QComboBox* subCombo_ = nullptr;
    QCheckBox* snapCheck_ = nullptr;
    QProgressBar* exportProgress_ = nullptr;
    QPushButton* exportCancelButton_ = nullptr;

    // Actions
    QAction* openAct_ = nullptr;
    QAction* importAct_ = nullptr;
    QAction* saveXmlAct_ = nullptr;
    QAction* exportAct_ = nullptr;
    QAction* quitAct_ = nullptr;
    QAction* undoAct_ = nullptr;
    QAction* redoAct_ = nullptr;
    QAction* addAct_ = nullptr;
    QAction* deleteAct_ = nullptr;
    QAction* renameAct_ = nullptr;
    QAction* moveAct_ = nullptr;
    QAction* clearAct_ = nullptr;
    QAction* snapAct_ = nullptr;
    QAction* playAct_ = nullptr;
    QAction* fullscreenAct_ = nullptr;
    QAction* exitFullscreenAct_ = nullptr;
    QActionGroup* hwdecGroup_ = nullptr;
    std::vector<QAction*> fileDependentActions_;

    // State
    QString filePath_;
    bool fileReady_ = false;
    double duration_ = 0.0;
    double mediaStart_ = 0.0;
    double position_ = 0.0;
    double seekTarget_ = -1.0;
    bool paused_ = true;
    bool eofReached_ = false;
    qlonglong frameNumber_ = -1;
    double fps_ = 0.0;
    QString videoFormat_;
    qlonglong videoWidth_ = 0;
    qlonglong videoHeight_ = 0;
    int selected_ = -1;
    bool syncingSelection_ = false;
    bool sidePanelWasVisible_ = true;
    ChapterManager manager_;
    uint64_t savedRevision_ = 0;
    std::shared_ptr<const std::vector<double>> keyframes_;

    std::optional<std::string> mkvmerge_;
    std::optional<std::string> mkvextract_;

    std::thread keyframeThread_;
    std::shared_ptr<std::atomic<bool>> keyframeCancel_;
    uint64_t keyframeGeneration_ = 0;

    std::thread exportThread_;
    std::atomic<bool> exportCancel_{false};
    bool exporting_ = false;
};

#endif // CHAPTER_EDITOR_MAINWINDOW_HPP
