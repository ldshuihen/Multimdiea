#pragma once

#include "MediaTypes.hpp"
#include <QString>
#include <vector>

namespace mm {

class QueuePersistence {
public:
    static QString defaultQueuePath();

    static bool saveTasks(const std::vector<ConvertTask>& tasks, const QString& path = {});
    static std::vector<ConvertTask> loadTasks(const QString& path = {});
};

} // namespace mm
