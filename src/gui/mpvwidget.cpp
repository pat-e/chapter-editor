#include "mpvwidget.hpp"

#include <mpv/client.h>
#include <mpv/render_gl.h>

#include <QGuiApplication>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QVariantList>
#include <QVariantMap>

#include <clocale>
#include <vector>

namespace {

void* getProcAddress(void* /*ctx*/, const char* name) {
    QOpenGLContext* glctx = QOpenGLContext::currentContext();
    return glctx ? reinterpret_cast<void*>(glctx->getProcAddress(QByteArray(name))) : nullptr;
}

QVariant nodeToVariant(const mpv_node* node) {
    switch (node->format) {
        case MPV_FORMAT_STRING:
            return QString::fromUtf8(node->u.string);
        case MPV_FORMAT_FLAG:
            return node->u.flag != 0;
        case MPV_FORMAT_INT64:
            return static_cast<qlonglong>(node->u.int64);
        case MPV_FORMAT_DOUBLE:
            return node->u.double_;
        case MPV_FORMAT_NODE_ARRAY: {
            QVariantList list;
            for (int i = 0; i < node->u.list->num; ++i) {
                list.append(nodeToVariant(&node->u.list->values[i]));
            }
            return list;
        }
        case MPV_FORMAT_NODE_MAP: {
            QVariantMap map;
            for (int i = 0; i < node->u.list->num; ++i) {
                map.insert(QString::fromUtf8(node->u.list->keys[i]),
                           nodeToVariant(&node->u.list->values[i]));
            }
            return map;
        }
        default:
            return {};
    }
}

}  // namespace

MpvWidget::MpvWidget(const QString& hwdec, QWidget* parent) : QOpenGLWidget(parent) {
    // libmpv refuses to start unless numbers are formatted the C way.
    std::setlocale(LC_NUMERIC, "C");
    mpv_ = mpv_create();
    if (!mpv_) {
        return;
    }

    auto opt = [this](const char* name, const char* value) { mpv_set_option_string(mpv_, name, value); };
    opt("vo", "libmpv");
    opt("hwdec", hwdec.toUtf8().constData());
    opt("pause", "yes");
    opt("keep-open", "always");
    opt("idle", "yes");
    opt("input-default-bindings", "no");
    opt("input-vo-keyboard", "no");
    opt("osc", "no");
    opt("osd-level", "0");
    opt("osd-bar", "no");
    // Report raw container timestamps so chapter times, keyframe times and playback agree.
    opt("rebase-start-time", "no");
    opt("hr-seek", "yes");
    opt("hr-seek-framedrop", "no");
    // A generous back-buffer makes backward frame stepping and re-seeking near the playhead fast.
    opt("cache", "yes");
    opt("demuxer-max-bytes", "256MiB");
    opt("demuxer-max-back-bytes", "256MiB");
    opt("sub-auto", "fuzzy");
    opt("audio-file-auto", "no");
    opt("ytdl", "no");
    // Bilinear chroma upscaling. With the default (lanczos, inherited from "scale"), libmpv's OpenGL
    // renderer garbles 10-bit P010 frames (what NVDEC, VA-API and Vulkan Video output for 10-bit
    // AV1/HEVC) after some seek sequences on GL 4.3+/GLES 3.1+ contexts: the picture turns into heavy
    // noise until the next keyframe. Bilinear avoids that code path and is cheaper for 4K scrubbing;
    // chroma is half resolution, so the visual difference is negligible.
    opt("cscale", "bilinear");

    if (mpv_initialize(mpv_) < 0) {
        mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
        return;
    }
    mpv_request_log_messages(mpv_, "error");

    struct Observed {
        const char* name;
        mpv_format format;
    };
    static constexpr Observed kObserved[] = {
        {"time-pos", MPV_FORMAT_DOUBLE},
        {"duration", MPV_FORMAT_DOUBLE},
        {"pause", MPV_FORMAT_FLAG},
        {"volume", MPV_FORMAT_DOUBLE},
        {"mute", MPV_FORMAT_FLAG},
        {"speed", MPV_FORMAT_DOUBLE},
        {"track-list", MPV_FORMAT_NODE},
        {"hwdec-current", MPV_FORMAT_STRING},
        {"estimated-frame-number", MPV_FORMAT_INT64},
        {"container-fps", MPV_FORMAT_DOUBLE},
        {"video-format", MPV_FORMAT_STRING},
        {"width", MPV_FORMAT_INT64},
        {"height", MPV_FORMAT_INT64},
        {"eof-reached", MPV_FORMAT_FLAG},
    };
    for (const auto& o : kObserved) {
        mpv_observe_property(mpv_, 0, o.name, o.format);
    }
    mpv_set_wakeup_callback(mpv_, &MpvWidget::wakeupCallback, this);
}

MpvWidget::~MpvWidget() {
    if (!mpv_) return;
    mpv_set_wakeup_callback(mpv_, nullptr, nullptr);
    makeCurrent();
    if (render_) {
        mpv_render_context_free(render_);
        render_ = nullptr;
    }
    doneCurrent();
    mpv_terminate_destroy(mpv_);
    mpv_ = nullptr;
}

void MpvWidget::initializeGL() {
    if (!mpv_ || render_) return;

    mpv_opengl_init_params glInit{&getProcAddress, nullptr};
    std::vector<mpv_render_param> params = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit},
    };

    // Hardware decoding interop (VA-API) needs the native display connection.
#if defined(QT_FEATURE_wayland) && QT_FEATURE_wayland == 1
    if (auto* wl = qApp->nativeInterface<QNativeInterface::QWaylandApplication>()) {
        if (wl->display()) params.push_back({MPV_RENDER_PARAM_WL_DISPLAY, wl->display()});
    }
#endif
#if defined(QT_FEATURE_xcb) && QT_FEATURE_xcb == 1
    if (auto* x11 = qApp->nativeInterface<QNativeInterface::QX11Application>()) {
        if (x11->display()) params.push_back({MPV_RENDER_PARAM_X11_DISPLAY, x11->display()});
    }
#endif
    params.push_back({MPV_RENDER_PARAM_INVALID, nullptr});

    if (mpv_render_context_create(&render_, mpv_, params.data()) < 0) {
        render_ = nullptr;
        qWarning("mpv: failed to create OpenGL render context");
        return;
    }
    mpv_render_context_set_update_callback(render_, &MpvWidget::renderUpdateCallback, this);

    if (!pendingFile_.isEmpty()) {
        const QString file = pendingFile_;
        pendingFile_.clear();
        loadFile(file);
    }
}

void MpvWidget::paintGL() {
    if (!render_) return;
    const qreal dpr = devicePixelRatioF();
    mpv_opengl_fbo fbo{static_cast<int>(defaultFramebufferObject()),
                       static_cast<int>(width() * dpr), static_cast<int>(height() * dpr), 0};
    int flipY = 1;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
        {MPV_RENDER_PARAM_FLIP_Y, &flipY},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    mpv_render_context_render(render_, params);
}

void MpvWidget::loadFile(const QString& path) {
    if (!mpv_) return;
    if (!render_) {
        pendingFile_ = path;
        return;
    }
    command({QStringLiteral("loadfile"), path});
}

void MpvWidget::stopPlayback() {
    pendingFile_.clear();
    command({QStringLiteral("stop")});
}

void MpvWidget::command(const QStringList& args) {
    if (!mpv_) return;
    std::vector<QByteArray> utf8;
    utf8.reserve(static_cast<size_t>(args.size()));
    for (const QString& a : args) utf8.push_back(a.toUtf8());
    std::vector<const char*> argv;
    for (const QByteArray& a : utf8) argv.push_back(a.constData());
    argv.push_back(nullptr);
    mpv_command_async(mpv_, 0, argv.data());
}

void MpvWidget::setPropertyString(const char* name, const QString& value) {
    if (mpv_) mpv_set_property_string(mpv_, name, value.toUtf8().constData());
}

void MpvWidget::setPropertyFlag(const char* name, bool value) {
    if (!mpv_) return;
    int flag = value ? 1 : 0;
    mpv_set_property(mpv_, name, MPV_FORMAT_FLAG, &flag);
}

void MpvWidget::setPropertyDouble(const char* name, double value) {
    if (mpv_) mpv_set_property(mpv_, name, MPV_FORMAT_DOUBLE, &value);
}

double MpvWidget::propertyDouble(const char* name, double fallback) const {
    double value = fallback;
    if (!mpv_ || mpv_get_property(mpv_, name, MPV_FORMAT_DOUBLE, &value) < 0) return fallback;
    return value;
}

QString MpvWidget::propertyString(const char* name) const {
    if (!mpv_) return {};
    char* raw = mpv_get_property_string(mpv_, name);
    if (!raw) return {};
    QString s = QString::fromUtf8(raw);
    mpv_free(raw);
    return s;
}

QVariant MpvWidget::propertyNode(const char* name) const {
    if (!mpv_) return {};
    mpv_node node;
    if (mpv_get_property(mpv_, name, MPV_FORMAT_NODE, &node) < 0) return {};
    QVariant v = nodeToVariant(&node);
    mpv_free_node_contents(&node);
    return v;
}

void MpvWidget::wakeupCallback(void* ctx) {
    QMetaObject::invokeMethod(static_cast<MpvWidget*>(ctx), "processMpvEvents", Qt::QueuedConnection);
}

void MpvWidget::renderUpdateCallback(void* ctx) {
    QMetaObject::invokeMethod(static_cast<MpvWidget*>(ctx), "onRenderUpdate", Qt::QueuedConnection);
}

void MpvWidget::onRenderUpdate() {
    if (render_ && (mpv_render_context_update(render_) & MPV_RENDER_UPDATE_FRAME)) {
        update();
    }
}

void MpvWidget::processMpvEvents() {
    while (mpv_) {
        mpv_event* event = mpv_wait_event(mpv_, 0);
        if (event->event_id == MPV_EVENT_NONE) break;
        switch (event->event_id) {
            case MPV_EVENT_PROPERTY_CHANGE: {
                auto* prop = static_cast<mpv_event_property*>(event->data);
                QVariant value;
                if (prop->format == MPV_FORMAT_DOUBLE) {
                    value = *static_cast<double*>(prop->data);
                } else if (prop->format == MPV_FORMAT_FLAG) {
                    value = *static_cast<int*>(prop->data) != 0;
                } else if (prop->format == MPV_FORMAT_INT64) {
                    value = static_cast<qlonglong>(*static_cast<int64_t*>(prop->data));
                } else if (prop->format == MPV_FORMAT_STRING) {
                    value = QString::fromUtf8(*static_cast<char**>(prop->data));
                } else if (prop->format == MPV_FORMAT_NODE) {
                    value = nodeToVariant(static_cast<mpv_node*>(prop->data));
                }
                emit propertyChanged(QString::fromUtf8(prop->name), value);
                break;
            }
            case MPV_EVENT_FILE_LOADED:
                emit fileLoaded();
                break;
            case MPV_EVENT_END_FILE: {
                auto* ef = static_cast<mpv_event_end_file*>(event->data);
                if (ef->reason == MPV_END_FILE_REASON_ERROR) {
                    emit fileEnded(true, QString::fromUtf8(mpv_error_string(ef->error)));
                }
                break;
            }
            case MPV_EVENT_PLAYBACK_RESTART:
                emit playbackRestarted();
                break;
            case MPV_EVENT_LOG_MESSAGE: {
                auto* msg = static_cast<mpv_event_log_message*>(event->data);
                qWarning("mpv [%s] %s", msg->prefix, QByteArray(msg->text).trimmed().constData());
                break;
            }
            default:
                break;
        }
    }
}

void MpvWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) emit doubleClicked();
    QOpenGLWidget::mouseDoubleClickEvent(event);
}

void MpvWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) emit clicked();
    QOpenGLWidget::mouseReleaseEvent(event);
}
