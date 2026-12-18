#ifndef EDITIDLE_H
#define EDITIDLE_H

#include <QJsonObject>

namespace EditIdle
{
    inline constexpr int DefaultMinutes = 5;
    inline constexpr int AllowedMinutes[] = {1, 3, 5, 10, 15, 30};
    inline constexpr const char *EnabledKey = "scheduleEditAutoLockEnabled";
    inline constexpr const char *MinutesKey = "scheduleEditAutoLockMinutes";

    // 古い端末設定や範囲外の値には初期値を使う。
    inline bool enabled(const QJsonObject &settings)
    {
        return settings.value(EnabledKey).toBool(true);
    }

    inline int minutes(const QJsonObject &settings)
    {
        const int value = settings.value(MinutesKey).toInt(DefaultMinutes);
        for (const int allowed : AllowedMinutes)
            if (value == allowed) return value;
        return DefaultMinutes;
    }
}

#endif // EDITIDLE_H
