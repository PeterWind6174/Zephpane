#pragma once
#include "exchange.h"
#include "transfer.h"
#include <functional>

namespace zeph {
// Copy across separately opened grants. Relative names only. An empty
// expected digest is for a newly selected import, never a reviewed restore.
using FileStep = std::function<bool(const FileProgress &, bool readyToPublish)>;
int copyVersion(const ZpFiles *source, const ZpFiles *target,
                FileResult &result, const FileStep &progress = {});
bool validRestore(const FileJob &job);
} // namespace zeph
