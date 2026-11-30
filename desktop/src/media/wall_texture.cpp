#include "media/wall_texture.hpp"

#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <gst/gl/gl.h>
#include <gst/gl/egl/gstgldisplay_egl.h>
#include <gst/gl/x11/gstgldisplay_x11.h>

namespace bacuri::vms::client
{
namespace
{
class WallContext : public QObject
{
  public:
    explicit WallContext(QObject* parent) : QObject(parent)
    {
        auto* shared = QOpenGLContext::globalShareContext();
        if (!shared)
            return;
        qt_.setShareContext(shared);
        qt_.setFormat(shared->format());
        if (!qt_.create())
            return;
        surface_.setFormat(qt_.format());
        surface_.create();
        if (!qt_.makeCurrent(&surface_))
            return;
        if (const auto* egl = qt_.nativeInterface<QNativeInterface::QEGLContext>()) {
            display_ = GST_GL_DISPLAY(gst_gl_display_egl_new_with_egl_display(egl->display()));
            if (display_)
                context_ =
                    gst_gl_context_new_wrapped(display_, guintptr(egl->nativeContext()), GST_GL_PLATFORM_EGL,
                                               qt_.isOpenGLES() ? GST_GL_API_GLES2 : desktopApi());
        } else if (const auto* glx = qt_.nativeInterface<QNativeInterface::QGLXContext>()) {
            if (const auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>())
                display_ = GST_GL_DISPLAY(gst_gl_display_x11_new_with_display(x11->display()));
            if (display_)
                context_ = gst_gl_context_new_wrapped(display_, guintptr(glx->nativeContext()),
                                                      GST_GL_PLATFORM_GLX, desktopApi());
        }
        if (context_) {
            gst_gl_context_activate(context_, TRUE);
            usable_ = gst_gl_context_fill_info(context_, nullptr);
            gst_gl_context_activate(context_, FALSE);
        }
        qt_.doneCurrent();
    }

    ~WallContext() override
    {
        if (context_)
            gst_object_unref(context_);
        if (display_)
            gst_object_unref(display_);
    }

    bool usable() const
    {
        return usable_;
    }

    void attach(GstElement* pipeline) const
    {
        auto* display = gst_context_new(GST_GL_DISPLAY_CONTEXT_TYPE, TRUE);
        gst_context_set_gl_display(display, display_);
        gst_element_set_context(pipeline, display);
        gst_context_unref(display);
        auto* application = gst_context_new("gst.gl.app_context", TRUE);
        gst_structure_set(gst_context_writable_structure(application), "context", GST_TYPE_GL_CONTEXT, context_,
                          nullptr);
        gst_element_set_context(pipeline, application);
        gst_context_unref(application);
    }

  private:
    GstGLAPI desktopApi() const
    {
        return qt_.format().profile() == QSurfaceFormat::CoreProfile ? GST_GL_API_OPENGL3 : GST_GL_API_OPENGL;
    }
    QOffscreenSurface surface_;
    QOpenGLContext qt_;
    GstGLDisplay* display_{};
    GstGLContext* context_{};
    bool usable_{};
};

WallContext& wallContext()
{
    static auto* context = new WallContext(qGuiApp);
    return *context;
}

class VideoNode : public QSGSimpleTextureNode
{
  public:
    ~VideoNode() override
    {
        delete texture();
    }
    NativeFrame::Sample current, previous;
};
} // namespace

bool wallContextAvailable()
{
    return wallContext().usable();
}

bool configureWallContext(GstElement* pipeline)
{
    if (!wallContextAvailable())
        return false;
    wallContext().attach(pipeline);
    return true;
}

bool isWallTexture(const NativeFrame::Sample& sample)
{
    auto* buffer = sample ? gst_sample_get_buffer(sample.get()) : nullptr;
    return buffer && gst_buffer_n_memory(buffer) == 1 && gst_is_gl_memory(gst_buffer_peek_memory(buffer, 0));
}

QSGNode* updateWallTexture(QSGNode* old, QQuickWindow* window, const QRectF& area,
                           const NativeFrame::Sample& sample)
{
    if (!sample || !window || area.isEmpty()) {
        delete old;
        return nullptr;
    }
    auto* node = static_cast<VideoNode*>(old);
    if (!node)
        node = new VideoNode;
    if (node->current != sample) {
        auto* buffer = gst_sample_get_buffer(sample.get());
        auto* memory = gst_buffer_n_memory(buffer) == 1 ? gst_buffer_peek_memory(buffer, 0) : nullptr;
        QSGTexture* texture{};
        if (memory && gst_is_gl_memory(memory)) {
            auto* gl = reinterpret_cast<GstGLMemory*>(memory);
            if (auto* sync = gst_buffer_get_gl_sync_meta(buffer))
                gst_gl_sync_meta_wait_cpu(sync, sync->context);
            texture = QNativeInterface::QSGOpenGLTexture::fromNative(
                gst_gl_memory_get_texture_id(gl), window,
                {gst_gl_memory_get_texture_width(gl), gst_gl_memory_get_texture_height(gl)});
        } else if (const auto picture = NativeFrame::decode(sample); !picture.image.isNull())
            texture = window->createTextureFromImage(picture.image);

        if (!texture) {
            delete node;
            return nullptr;
        }
        delete node->texture();
        node->setTexture(texture);
        node->setFiltering(QSGTexture::Linear);
        node->previous = std::exchange(node->current, sample);
    }
    const auto fit = QSizeF(node->texture()->textureSize()).scaled(area.size(), Qt::KeepAspectRatio);
    node->setRect(QRectF(area.center() - QPointF(fit.width() / 2, fit.height() / 2), fit));
    return node;
}
} // namespace bacuri::vms::client
