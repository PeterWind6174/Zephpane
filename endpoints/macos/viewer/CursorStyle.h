#pragma once
#include "pointer.h"
#import <AppKit/AppKit.h>

namespace zeph {
// Local system cursors follow the mouse at display speed even when no video
// frame changed. Cursor rectangles restrict the change to the remote image.
inline NSCursor *surfaceCursor(PointerShape shape) {
  switch (shape) {
  case PointerShape::Text:
    return NSCursor.IBeamCursor;
  case PointerShape::Link:
    return NSCursor.pointingHandCursor;
  case PointerShape::Cross:
    return NSCursor.crosshairCursor;
  case PointerShape::Move:
    return NSCursor.openHandCursor;
  case PointerShape::Forbidden:
    return NSCursor.operationNotAllowedCursor;
  case PointerShape::Busy: {
    static NSCursor *busy;
    if (!busy) {
      auto arrow = NSCursor.arrowCursor;
      auto base = arrow.image;
      auto size = NSMakeSize(base.size.width + 9, base.size.height);
      auto image = [NSImage
           imageWithSize:size
                 flipped:NO
          drawingHandler:^BOOL(NSRect rect) {
            [base drawAtPoint:NSZeroPoint
                     fromRect:NSZeroRect
                    operation:NSCompositingOperationSourceOver
                     fraction:1];
            auto ring = [NSBezierPath
                bezierPathWithOvalInRect:NSMakeRect(rect.size.width - 12,
                                                    rect.size.height - 12, 9,
                                                    9)];
            [NSColor.whiteColor setStroke];
            ring.lineWidth = 4;
            [ring stroke];
            [NSColor.systemBlueColor setStroke];
            ring.lineWidth = 2;
            [ring stroke];
            return YES;
          }];
      busy = [[NSCursor alloc] initWithImage:image hotSpot:arrow.hotSpot];
    }
    return busy;
  }
  case PointerShape::Horizontal:
  case PointerShape::Vertical:
  case PointerShape::NorthWest:
  case PointerShape::NorthEast:
    if (@available(macOS 15, *)) {
      const auto side =
          shape == PointerShape::Horizontal ? NSCursorFrameResizePositionLeft
          : shape == PointerShape::Vertical ? NSCursorFrameResizePositionTop
          : shape == PointerShape::NorthWest
              ? NSCursorFrameResizePositionTopLeft
              : NSCursorFrameResizePositionTopRight;
      return [NSCursor
          frameResizeCursorFromPosition:side
                           inDirections:NSCursorFrameResizeDirectionsAll];
    }
    return shape == PointerShape::Horizontal ? NSCursor.resizeLeftRightCursor
                                             : NSCursor.resizeUpDownCursor;
  default:
    return NSCursor.arrowCursor;
  }
}
} // namespace zeph
