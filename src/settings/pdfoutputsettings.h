#pragma once

#include <QJsonObject>

namespace PdfOutputSettings
{
inline constexpr char OpenAfterExport[] = "openAfterPdfExport";
inline constexpr char OpenAfterSplit[] = "openAfterGuidancePdfSplit";
inline constexpr char SkipGuidanceReportDiscardConfirmation[] = "skipGuidanceReportPdfDiscardConfirmation";

// 以前の端末設定に項目がなければ自動表示する。
inline bool openAfterSave(const QJsonObject &settings, const char *key)
{
    return settings.value(key).toBool(true);
}
}
