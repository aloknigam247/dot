#pragma once

// Render the real scene graph without a native window, so desktop size cannot
// constrain pixel probes. Select the software backend before constructing one.

#include <QDebug>
#include <QImage>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSGRendererInterface>

#include <optional>

namespace dot {

class QuickRasterizer {
public:
    static void useSoftwareBackend() {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    }

    QImage render(QQuickItem *item, std::optional<qreal> targetDpr = {}) {
        const int width = static_cast<int>(item->width());
        const int height = static_cast<int>(item->height());
        item->setParentItem(m_window.contentItem());
        m_window.resize(width, height);

        const qreal dpr = targetDpr.value_or(m_window.devicePixelRatio());
        if(!qIsFinite(dpr) || dpr <= 0) {
            qWarning() << "Invalid scene graph capture DPR" << dpr;
            return {};
        }

        const QSize pixelSize(qRound(width * dpr), qRound(height * dpr));
        if(m_image.isNull() || m_image.size() != pixelSize ||
           !qFuzzyCompare(m_image.devicePixelRatio(), dpr)) {
            m_image = QImage(pixelSize, QImage::Format_ARGB32_Premultiplied);
            if(m_image.isNull()) {
                qWarning() << "Could not allocate the scene graph capture" << pixelSize;
                return {};
            }
            m_image.setDevicePixelRatio(dpr);
            m_image.fill(Qt::transparent);
            QQuickRenderTarget target = QQuickRenderTarget::fromPaintDevice(&m_image);
            target.setDevicePixelRatio(dpr);
            m_window.setRenderTarget(target);
        }

        m_control.polishItems();
        m_control.sync();
        m_control.render();
        return m_image;
    }

    // True when one rendered pixel equals one logical pixel. Pixel-probe tests
    // address the image in logical coordinates and goldens are stored at 1:1,
    // so a scaled surface must fail the test rather than silently shift every
    // probe. CTest pins QT_ENABLE_HIGHDPI_SCALING=0 for those targets.
    bool isUnscaled() const {
        return qFuzzyCompare(m_window.effectiveDevicePixelRatio(), qreal(1));
    }

    QQuickWindow *window() { return &m_window; }

private:
    // The paint device must outlive the scene graph.
    QImage m_image;
    QQuickRenderControl m_control;
    QQuickWindow m_window{ &m_control };
};

} // namespace dot
