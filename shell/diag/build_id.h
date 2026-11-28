/*
 * DIAGNOSTICS ONLY (drop with diag commits before release).
 * Startup build identity stamp for target log correlation.
 */
#pragma once
#include <cstdio>
#include "config/common.h"
#include "logging/logging.h"
namespace ivi::diag {
inline void LogBuildIdentity() {
  const char* msg =
      "[Build] sha=%s built=%s %s gate=present_gate diag=hide_probe\n";
  ihs::log::info("[Build] sha={} built={} {} gate=present_gate diag=hide_probe",
                 kGitCommitHash, __DATE__, __TIME__);
  std::fprintf(stderr, msg, kGitCommitHash, __DATE__, __TIME__);
  std::fflush(stderr);
}
}  // namespace ivi::diag
