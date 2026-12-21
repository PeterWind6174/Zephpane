#pragma once

#include <QBuffer>
#include <QImage>
#include <QtEndian>

// Keep each application within the original 32 x 32 BGRA wire budget.
// The Shell worker can often fit a real 2x icon in less space as a PNG.
namespace zeph::artwork {
constexpr auto maxWire = 5464;

inline QString highResolution(const QImage &source) {
  if (source.width() != source.height() || source.width() < 48)
    return {};
  for (int size : {64, 48}) {
    if (size > source.width())
      continue;
    QBuffer png;
    png.open(QIODevice::WriteOnly);
    const auto icon = source.width() == size ? source :
        source.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (icon.save(&png, "PNG") && png.size() <= (maxWire - 4) / 4 * 3)
      return "png:" + QString::fromLatin1(png.data().toBase64());
  }
  return {};
}

inline QString dataUrl(const QString &encoded) {
  if (encoded.isEmpty() || encoded.size() > maxWire)
    return {};
  const bool png = encoded.startsWith("png:");
  const auto bytes = QByteArray::fromBase64(encoded.sliced(png ? 4 : 0).toLatin1(),
                                           QByteArray::AbortOnBase64DecodingErrors);
  QImage image;
  if (png) {
    if (bytes.size() < 33 || !bytes.startsWith("\x89PNG\r\n\x1a\n") ||
        bytes.mid(12, 4) != "IHDR")
      return {};
    const auto width = qFromBigEndian<quint32>(bytes.constData() + 16);
    if ((width != 48 && width != 64) || qFromBigEndian<quint32>(bytes.constData() + 20) != width ||
        !image.loadFromData(bytes, "PNG") || image.size() != QSize(int(width), int(width)))
      return {};
    image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  } else {
    if (bytes.size() != 4096)
      return {};
    image = QImage(reinterpret_cast<const uchar *>(bytes.constData()), 32, 32, 128,
                   QImage::Format_ARGB32_Premultiplied);
  }
  // Give the UI and local helpers only pixels, without remote image metadata.
  const QImage pixels(image.constBits(), image.width(), image.height(), image.bytesPerLine(),
                      image.format());
  QBuffer result;
  result.open(QIODevice::WriteOnly);
  if (!pixels.save(&result, "PNG"))
    return {};
  return "data:image/png;base64," + QString::fromLatin1(result.data().toBase64());
}
} // namespace zeph::artwork
