#pragma once
#include "pointer.h"
#include <windows.h>

namespace zeph {
inline PointerShape systemPointer(HCURSOR handle) {
  using Shape = PointerShape;
  struct Mapping {
    HCURSOR handle;
    Shape shape;
  };
  static const Mapping known[] = {
      {LoadCursorW(nullptr, IDC_IBEAM), Shape::Text},
      {LoadCursorW(nullptr, IDC_HAND), Shape::Link},
      {LoadCursorW(nullptr, IDC_CROSS), Shape::Cross},
      {LoadCursorW(nullptr, IDC_SIZEALL), Shape::Move},
      {LoadCursorW(nullptr, IDC_SIZEWE), Shape::Horizontal},
      {LoadCursorW(nullptr, IDC_SIZENS), Shape::Vertical},
      {LoadCursorW(nullptr, IDC_SIZENWSE), Shape::NorthWest},
      {LoadCursorW(nullptr, IDC_SIZENESW), Shape::NorthEast},
      {LoadCursorW(nullptr, IDC_NO), Shape::Forbidden},
      {LoadCursorW(nullptr, IDC_WAIT), Shape::Busy},
      {LoadCursorW(nullptr, IDC_APPSTARTING), Shape::Busy}};
  for (const auto &entry : known)
    if (handle && handle == entry.handle)
      return entry.shape;
  return Shape::Arrow;
}
} // namespace zeph
