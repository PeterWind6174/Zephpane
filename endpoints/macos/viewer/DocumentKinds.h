#pragma once
#include <QJsonObject>
#include <QStringList>

namespace zeph::document {
inline bool solution(const QString &suffix) {
  return suffix == "sln" || suffix == "slnx";
}
inline QStringList extensions(QString profile) {
  // Treat the catalog value as a category, never as a list of types supplied
  // by another computer. Unrecognised apps still accept explicit file drops.
  if (profile == "word") return {"docx", "rtf", "odt", "txt"};
  if (profile == "sheet") return {"xlsx", "csv", "tsv", "ods"};
  if (profile == "slides") return {"pptx", "odp"};
  if (profile == "pdf") return {"pdf"};
  if (profile == "image") return {"png", "jpg", "jpeg", "tif", "tiff", "bmp", "webp"};
  if (profile == "studio" || profile == "studioSolutions") {
    QStringList files{"cpp", "cc", "cxx", "h", "hpp", "c", "cs", "xml", "json"};
    if (profile == "studioSolutions") files << "sln" << "slnx";
    return files;
  }
  if (profile == "code" || profile == "text") {
    QStringList files{"txt", "md", "log", "csv", "tsv", "json", "xml"};
    if (profile == "code")
      files << "cpp" << "cc" << "cxx" << "h" << "hpp" << "c" << "cs" << "rs";
    return files;
  }
  return {};
}
inline QString profileFor(const QJsonObject &entry) {
  if (!entry.value("documents").toBool()) return {};
  const auto profile = entry.value("documentProfile").toString();
  if (profile == "studio" && entry.value("solutionReview").toBool()) return "studioSolutions";
  if (!extensions(profile).isEmpty()) return profile;
  // Earlier hosts and some packaged apps report only a display name.
  const auto title = entry.value("title").toString().toLower().simplified();
  if (title.contains("visual studio code") || title == "vs code" || title == "zcode") return "code";
  if (title.startsWith("visual studio ") && title.size() > 14 && title.at(14).isDigit()) return "studio";
  if (title == "word" || title == "microsoft word") return "word";
  if (title == "excel" || title == "microsoft excel") return "sheet";
  if (title == "powerpoint" || title == "microsoft powerpoint") return "slides";
  if (title == "notepad" || title == "记事本" || title == "記事本") return "text";
  return {};
}
} // namespace zeph::document
