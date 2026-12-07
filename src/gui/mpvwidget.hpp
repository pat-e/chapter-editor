#ifndef CHAPTER_EDITOR_MPVWIDGET_HPP
#define CHAPTER_EDITOR_MPVWIDGET_HPP

#include <QOpenGLWidget>
#include <QString>
#include <QStringList>
#include <QVariant>

struct mpv_handle;
struct mpv_render_context;

// Video surface backed by libmpv's OpenGL render API. Playback, audio and subtitles are handled
// by mpv; hardware decoding uses zero-copy interop where the platform supports it.
class MpvWidget final : public QOpenGLWidget {
    Q_OBJECT

public:
    explicit MpvWidget(const QString& hwdec, QWidget* parent = nullptr);
    ~MpvWidget() override;

    bool isValid() const { return mpv_ != nullptr; }

    // Loads a file once the GL surface exists (mpv needs a render context before video starts).
    void loadFile(const QString& path);
    void stopPlayback();

    void command(const QStringList& args);
    void setPropertyString(const char* name, const QString& value);
    void setPropertyFlag(const char* name, bool value);
    void setPropertyDouble(const char* name, double value);
    double propertyDouble(const char* name, double fallback = 0.0) const;
    QString propertyString(const char* name) const;
    QVariant propertyNode(const char* name) const;

signals:
    void propertyChanged(const QString& name, const QVariant& value);
    void fileLoaded();
    void fileEnded(bool error, const QString& message);
    void playbackRestarted();
    void doubleClicked();
    void clicked();

protected:
    void initializeGL() override;
    void paintGL() override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    Q_INVOKABLE void processMpvEvents();
    Q_INVOKABLE void onRenderUpdate();
    static void wakeupCallback(void* ctx);
    static void renderUpdateCallback(void* ctx);

    mpv_handle* mpv_ = nullptr;
    mpv_render_context* render_ = nullptr;
    QString pendingFile_;
};

#endif // CHAPTER_EDITOR_MPVWIDGET_HPP
