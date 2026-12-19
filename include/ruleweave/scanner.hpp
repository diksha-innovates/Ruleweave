#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "ruleweave/rules.hpp"

namespace ruleweave {

struct Finding {
    std::string file;
    std::size_t line;
    std::size_t column;
    std::string rule_id;
    Severity severity;
    std::string message;
};

struct ScanResult {
    std::vector<Finding> findings;
    std::vector<std::string> errors;
    std::size_t files_scanned = 0;
};

// Findings are in source order.
std::vector<Finding> scan_text(const std::string& file, std::string_view text,
                               const std::vector<Rule>& rules);

// Scans one file, or every C/C++ file below a directory, adding to result.
void scan_path(const std::string& path, const std::vector<Rule>& rules, ScanResult& result);

bool read_file(const std::string& path, std::string& out);

}  // namespace ruleweave
