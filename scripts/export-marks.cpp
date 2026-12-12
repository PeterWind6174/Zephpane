#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QProcess>
#include <QSvgRenderer>

// Render only the original marks in endpoints/ui/marks. Rebuild both desktop
// icons from the selected source and leave the alternatives viewable in QML.
int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  if (argc != 3)
    return 2;
  QString file = QString::fromLocal8Bit(argv[1]);
  QSvgRenderer renderer(file);
  if (!renderer.isValid())
    return 3;
  auto base = QString::fromLocal8Bit(argv[2]);
  auto path = base + ".iconset";
  if (!QDir().mkpath(path))
    return 4;
  auto render = [&](int px) {
    QImage image(px, px, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    renderer.render(&painter);
    painter.end();
    return image;
  };
  for (int size : {16, 32, 128, 256, 512})
    for (int scale : {1, 2})
      if (!render(scale * size)
               .save(path + QString("/icon_%1x%1%2.png")
                                .arg(size)
                                .arg(scale == 1 ? "" : "@2x")))
        return 5;
  if (!render(256).save(base + ".ico", "ICO"))
    return 6;
  return QProcess::execute("/usr/bin/iconutil",
                           {"-c", "icns", "-o", base + ".icns", path});
}
