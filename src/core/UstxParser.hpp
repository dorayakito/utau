#pragma once
// Import of OpenUtau projects (.ustx, YAML). Notes, parts, the first tempo, pitch points (as
// Mode2 points) and note vibrato are imported; tempo changes, tuning, expression curves and the
// singer are not (reported in `warnings`).
#include "core/Models.hpp"

#include <string>
#include <vector>

namespace utau::core {

struct UstxImportResult {
    Project project;
    std::vector<std::string> warnings; ///< Features present in the file that were not imported
};

/// Loads a .ustx file. Returns false with `error` set if the file cannot be read or is not a
/// valid USTX project. Files larger than the cap are refused before parsing.
bool loadUstxFile(const std::string& filePath, UstxImportResult& out, std::string& error);

} // namespace utau::core
