#include "ruleweave/scanner.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace ruleweave {
namespace {

bool is_source(const fs::path& p) {
    static const std::set<std::string> kExtensions = {".c", ".cc", ".cpp", ".cxx",
                                                      ".h", ".hh", ".hpp", ".hxx"};
    return kExtensions.count(p.extension().string()) > 0;
}

bool is_skipped_dir(const fs::path& p) {
    const std::string name = p.filename().string();
    return name == ".git" || name == "build" || name == "node_modules";
}

void scan_file(const std::string& path, const std::vector<Rule>& rules, ScanResult& result) {
    std::string text;
    if (!read_file(path, text)) {
        result.errors.push_back("cannot read " + path);
        return;
    }
    ++result.files_scanned;
    for (Finding& f : scan_text(path, text, rules)) result.findings.push_back(std::move(f));
}

}  // namespace

bool read_file(const std::string& path, std::string& out) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

std::vector<Finding> scan_text(const std::string& file, std::string_view text,
                               const std::vector<Rule>& rules) {
    std::vector<Finding> findings;
    const std::vector<Token> tokens = lex(text);
    for (auto at = tokens.begin(); at != tokens.end(); ++at) {
        for (const Rule& rule : rules) {
            const auto& p = rule.pattern;
            if (p.empty() || p.size() > static_cast<std::size_t>(tokens.end() - at)) continue;
            const bool match = std::equal(p.begin(), p.end(), at, [](const Token& a, const Token& b) {
                return a.kind == b.kind && a.text == b.text;
            });
            if (match) {
                findings.push_back(
                    {file, at->line, at->column, rule.id, rule.severity, rule.message});
            }
        }
    }
    return findings;
}

void scan_path(const std::string& path, const std::vector<Rule>& rules, ScanResult& result) {
    std::error_code ec;
    if (!fs::is_directory(path, ec)) {
        scan_file(path, rules, result);  // a file named explicitly is always scanned
        return;
    }
    std::vector<std::string> files;
    fs::recursive_directory_iterator it(path, ec);
    while (!ec && it != fs::recursive_directory_iterator()) {
        std::error_code type_ec;
        if (it->is_directory(type_ec)) {
            if (is_skipped_dir(it->path())) it.disable_recursion_pending();
        } else if (it->is_regular_file(type_ec) && is_source(it->path())) {
            files.push_back(it->path().string());
        }
        it.increment(ec);
    }
    if (ec) result.errors.push_back("cannot walk " + path + ": " + ec.message());
    std::sort(files.begin(), files.end());  // directory order differs between systems
    for (const std::string& f : files) scan_file(f, rules, result);
}

}  // namespace ruleweave
