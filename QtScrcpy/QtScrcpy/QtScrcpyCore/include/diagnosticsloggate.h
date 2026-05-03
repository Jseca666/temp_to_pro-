#pragma once

namespace qsc {
namespace diagnostics {

enum class LogCategory {
    AiBox,
    System
};

bool envFlagEnabled(const char *name);
void initializeFromEnvironment();
bool tuningModeEnabled();
bool aiBoxLogEnabled();
bool systemLogEnabled();
bool logCategoryEnabled(LogCategory category);
void setTuningModeEnabled(bool enabled);
void setAiBoxLogEnabled(bool enabled);
void setSystemLogEnabled(bool enabled);

} // namespace diagnostics
} // namespace qsc
