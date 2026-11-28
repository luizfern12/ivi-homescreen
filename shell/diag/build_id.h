/*
 * DIAGNOSTICS ONLY (drop with diag commits before release).
 * Startup build identity stamp for target log correlation.
 */
#pragma once
#include <cstdio>
#include "config/common.h"
#if __has_include("config/git_build_id.h")
#include "config/git_build_id.h"
#endif
#include "logging/logging.h"
namespace ivi::diag {
inline const char* BuildGitSha() {
#if __has_include("config/git_build_id.h")
  return ivi::kGitCommitHashBuild;
#else
  return kGitCommitHash;
#endif
}
inline void LogBuildIdentity() {
  const char* sha = BuildGitSha();
  ihs::log::info("[Build] sha={} built={} {} gate=present_gate diag=hide_probe",
                 sha, __DATE__, __TIME__);
  std::fprintf(stderr,
               "[Build] sha=%s built=%s %s gate=present_gate diag=hide_probe\n",
               sha, __DATE__, __TIME__);
  std::fflush(stderr);
}
}  // namespace ivi::diag
