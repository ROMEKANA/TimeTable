#ifndef SALARYSETTINGS_H
#define SALARYSETTINGS_H

#include "../teacher/teacherPay.h"

#include <QJsonObject>

namespace SalarySettings
{
    inline constexpr TeacherPay::Rates Defaults{2000, 1000, 500, 0};

    inline constexpr const char *OneOnTwoKey = "salaryOneOnTwoRate";
    inline constexpr const char *OneOnOneKey = "salaryOneOnOneRate";
    inline constexpr const char *HighSchoolKey = "salaryHighSchoolAllowance";
    inline constexpr const char *TransportKey = "salaryTransportPay";

    // 共有マスターの既存値を読み、未設定の項目だけ呼び出し側の既定値を使う。
    inline TeacherPay::Rates fromSettings(const QJsonObject &settings,
                                                 const TeacherPay::Rates &fallback = Defaults)
    {
        const auto amount = [&settings](const char *key, int defaultValue)
        {
            return qBound(0, settings.value(key).toInt(defaultValue), TeacherPay::Maximum);
        };
        return {amount(OneOnTwoKey, fallback.oneOnTwo), amount(OneOnOneKey, fallback.oneOnOne),
                amount(HighSchoolKey, fallback.highSchool), amount(TransportKey, fallback.transport)};
    }

    // 他のマスター項目を保ったまま、給与既定値の項目だけを書き戻す。
    inline void writeSettings(QJsonObject &settings, const TeacherPay::Rates &rates)
    {
        settings[OneOnTwoKey] = rates.oneOnTwo;
        settings[OneOnOneKey] = rates.oneOnOne;
        settings[HighSchoolKey] = rates.highSchool;
        settings[TransportKey] = rates.transport;
    }
}

#endif
