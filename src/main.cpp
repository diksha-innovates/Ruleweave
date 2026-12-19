#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ruleweave/rules.hpp"
#include "ruleweave/scanner.hpp"

#ifndef RULEWEAVE_VERSION
#define RULEWEAVE_VERSION "0.0.0"
#endif

namespace {

void usage(std::ostream& os) {
    os << "ruleweave " << RULEWEAVE_VERSION << " - token-level rules for C and C++ source\n\n"
       << "usage:\n"
       << "  ruleweave scan [--rules FILE] [path ...]   scan files or directories (default: .)\n"
       << "  ruleweave rules [--rules FILE]             list rules\n"
       << "  ruleweave version\n\n"
       << "--rules FILE replaces the built-in rules with the ones in FILE\n"
       << "exit codes: 0 clean, 1 findings, 2 usage or I/O error\n";
}

int run(const std::string& cmd, const std::vector<std::string>& args) {
    std::string rules_file;
    std::vector<std::string> paths;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--rules") {
            if (i + 1 >= args.size()) throw std::runtime_error("--rules needs a file");
            rules_file = args[++i];
        } else if (!args[i].empty() && args[i][0] == '-') {
            throw std::runtime_error("unknown option " + args[i]);
        } else {
            paths.push_back(args[i]);
        }
    }

    std::vector<ruleweave::Rule> rules;
    if (rules_file.empty()) {
        rules = ruleweave::builtin_rules();
    } else {
        std::string text;
        if (!ruleweave::read_file(rules_file, text)) {
            throw std::runtime_error("cannot read " + rules_file);
        }
        rules = ruleweave::parse_rules(text, rules_file);
    }

    if (cmd == "rules") {
        if (!paths.empty()) throw std::runtime_error("rules does not take paths");
        for (const auto& r : rules) {
            std::cout << r.id << "  [" << to_string(r.severity) << "]  " << r.message << "\n";
        }
        return 0;
    }

    if (paths.empty()) paths.push_back(".");
    ruleweave::ScanResult result;
    for (const std::string& p : paths) scan_path(p, rules, result);
    for (const auto& f : result.findings) {
        std::cout << f.file << ":" << f.line << ":" << f.column << ": [" << to_string(f.severity)
                  << "] " << f.rule_id << " " << f.message << "\n";
    }
    for (const std::string& e : result.errors) std::cerr << "ruleweave: " << e << "\n";
    std::cerr << result.findings.size() << " finding(s) in " << result.files_scanned
              << " file(s) scanned\n";
    if (!result.errors.empty()) return 2;
    return result.findings.empty() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "version" || cmd == "--version") {
        std::cout << "ruleweave " << RULEWEAVE_VERSION << "\n";
        return 0;
    }
    if (cmd == "help" || cmd == "--help" || cmd == "-h") {
        usage(std::cout);
        return 0;
    }
    if (cmd != "scan" && cmd != "rules") {
        usage(std::cerr);
        return 2;
    }
    try {
        return run(cmd, std::vector<std::string>(argv + 2, argv + argc));
    } catch (const std::exception& e) {
        std::cerr << "ruleweave: " << e.what() << "\n";
        return 2;
    }
}
