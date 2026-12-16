#pragma once
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>

// Only used for the opt-in trial with six freshly generated samples. Some
// Windows apps are published under their registered ID, not an image path.
namespace officeSamples {
struct Sample {
  QString name, exe, ext, registered;

  bool app(const QString &identity) const {
    return (!registered.isEmpty() &&
            identity.compare(registered, Qt::CaseInsensitive) == 0) ||
           identity.endsWith("\\" + exe, Qt::CaseInsensitive);
  }
  bool title(const QString &value, const QString &token) const {
    static const QRegularExpression allowed(R"(\A[a-f0-9]{16}\z)");
    if (!allowed.match(token).hasMatch())
      return false;
    const QRegularExpression match(
        R"(\A[*●•·\s\x{200e}]*ZP)" + name + token + "(?:\\." + ext +
        R"()?(?=[\s*●•·\x{200e}]|\z))");
    return match.match(value).hasMatch();
  }
  int id(const QMap<int, QJsonObject> &sources, const QString &token) const {
    int found = 0;
    for (const auto &row : sources) {
      if (!title(row["title"].toString(), token))
        continue;
      // Duplicate or blocked samples are never resolved by Z-order.
      if (found || !app(row["app"].toString()) || row["activeDialog"].toBool() ||
          row["restricted"].toBool() || row["owner"].toInt() ||
          row["id"].toInt() <= 0)
        return 0;
      found = row["id"].toInt();
    }
    return found;
  }
};
inline const Sample cases[] = {
    {"Note", "notepad.exe", "txt", "Microsoft.WindowsNotepad_8wekyb3d8bbwe!App"},
    {"Code", "Code.exe", "txt", "Microsoft.VisualStudioCode"},
    {"VS", "devenv.exe", "cpp", {}},
    {"Word", "WINWORD.EXE", "docx", "Microsoft.Office.WINWORD.EXE.15"},
    {"Excel", "EXCEL.EXE", "xlsx", "Microsoft.Office.EXCEL.EXE.15"},
    {"PPT", "POWERPNT.EXE", "pptx", "Microsoft.Office.POWERPNT.EXE.15"}};
} // namespace officeSamples
