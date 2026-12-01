#pragma once

#include <QString>

namespace album {

// 无 QtTest 环境下的轻量自检：--selftest 直接跑一遍核心逻辑并返回失败数。
// Windows GUI 子系统没有 stdout，结果写入 logPath。
int runSelfTest(const QString &baseDir, const QString &logPath);

} // namespace album
