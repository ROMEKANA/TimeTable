#ifndef SCHEDULEWEEKJSON_H
#define SCHEDULEWEEKJSON_H

#include "scheduleWeek.h"

#include <QByteArray>
#include <optional>

namespace ScheduleWeekJson
{
    QByteArray encode(const ScheduleWeek &week);
    std::optional<ScheduleWeek> decode(const QByteArray &json, int studentCapacity);

    QByteArray encodeLesson(const LessonData &lesson);
    std::optional<LessonData> decodeLesson(const QByteArray &json);
}

#endif
