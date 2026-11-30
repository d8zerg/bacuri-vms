#pragma once

#include "media/native_frame.hpp"
#include <QRectF>

class QQuickWindow;
class QSGNode;
using GstElement = struct _GstElement;

namespace bacuri::vms::client
{
bool configureWallContext(GstElement* pipeline);
bool wallContextAvailable();
bool isWallTexture(const NativeFrame::Sample& sample);
QSGNode* updateWallTexture(QSGNode* node, QQuickWindow* window, const QRectF& area,
                           const NativeFrame::Sample& sample);
} // namespace bacuri::vms::client
