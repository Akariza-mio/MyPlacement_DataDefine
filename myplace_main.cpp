#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#endif

#include "initial_place_io.h"
#include "placement_report.h"
#include "GlobalPlacement.h"
#include "legalcheck.h"
#include "legalizer.h"
#include "plot.h"
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
    struct Options {
        std::string inputDirectory;
        std::string benchmark;
        std::string method = "random";
        std::string initialMethod;
        unsigned int seed = 42;
        fs::path outputDirectory;
        fs::path output;
        fs::path report;
        fs::path initialOutput;
        fs::path iterationLog;
        fs::path groups;
        bool legalize = false;
        bool progress = false;
        fs::path plot;
        fs::path violations;
        fs::path gds;
    };

    struct ParserLogCapture {
        std::streambuf* previous;
        explicit ParserLogCapture(std::streambuf* buffer) : previous(std::cout.rdbuf(buffer)) {}
        ~ParserLogCapture() { std::cout.rdbuf(previous); }
    };

    std::vector<std::string> utf8Arguments(int argc, char** argv) {
        std::vector<std::string> result;
#ifdef _WIN32
        (void)argc; (void)argv;
        int count = 0;
        wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!wide) throw std::runtime_error("Cannot read Unicode command-line arguments");
        std::unique_ptr<void, decltype(&LocalFree)> storage(wide, &LocalFree);
        result.reserve(count);
        for (int i = 0; i < count; ++i) result.push_back(fs::path(wide[i]).u8string());
#else
        result.assign(argv, argv + argc);
#endif
        return result;
    }

    std::string outputFileName(const fs::path& path) {
#ifdef _WIN32
        const auto wide = path.wstring();
        BOOL replaced = FALSE;
        const UINT page = GetACP();
        const DWORD flags = page == CP_UTF8 ? 0 : WC_NO_BEST_FIT_CHARS;
        const int count = WideCharToMultiByte(page, flags, wide.data(), int(wide.size()),
            nullptr, 0, nullptr, page == CP_UTF8 ? nullptr : &replaced);
        if (!count || replaced) throw std::invalid_argument("Output path cannot be represented by the Windows file API");
        std::string result(count, '\0');
        WideCharToMultiByte(page, flags, wide.data(), int(wide.size()), &result[0], count,
            nullptr, page == CP_UTF8 ? nullptr : &replaced);
        if (replaced) throw std::invalid_argument("Output path contains unsupported characters");
        return result;
#else
        return path.string();
#endif
    }

    void usage(std::ostream& out) {
        out << "Usage: myplace --input-dir DIR --benchmark NAME [--output FILE] [--output-dir DIR]\n"
            "               [--method random|cluster|quadratic|global] [--seed UINT] [--report FILE]\n"
            "               [--initial random|cluster|quadratic]\n"
            "               [--groups FILE] [--legalize] [--plot FILE] [--violations FILE] [--gds FILE]\n"
            "               [--progress]\n\n"
            "Reads NAME.nodes/.pl/.scl/.nets, keeps fixed modules unchanged,\n"
            "and writes a placement. Overlaps are allowed unless --legalize is used.\n"
            "Defaults: method random, seed 42, categorized outputs under res/NAME/METHOD.\n"
            "With --output alone, the report and iteration log default to files beside it.\n"
            "Quadratic placement starts at the core center and ignores the seed.\n"
            "--initial runs an initialization method before --method global and saves its placement.\n"
            "--groups saves a cluster-membership CSV when cluster initialization is used.\n"
            "--legalize runs LegalChecker -> Tetris legalizer -> LegalChecker.\n"
            "--violations writes the pre-legalization violation view and requires --legalize.\n"
            "--plot / --gds write a BMP / GDSII view of the final placement.\n"
            "--progress adds short stage messages for the run script.\n"
            "Only orientation N is supported in this stage.\n";
    }

    bool isInitialMethod(const std::string& method) {
        return method == "random" || method == "cluster" || method == "quadratic";
    }

    void setOutputPaths(Options& options) {
        if (options.outputDirectory.empty() && options.output.empty())
            options.outputDirectory = fs::path("res") / fs::u8path(options.benchmark) / options.method;

        if (!options.outputDirectory.empty()) {
            const std::string stage = options.legalize ? "final" : options.method;
            if (options.output.empty())
                options.output = options.outputDirectory / "placement" / (stage + ".pl");
            if (options.report.empty())
                options.report = options.outputDirectory / "reports" / (stage + ".json");
            if (options.method == "global")
                options.iterationLog = options.outputDirectory / "logs" / "global-iterations.csv";
            if (!options.initialMethod.empty())
                options.initialOutput = options.outputDirectory / "placement" / "initial.pl";
            return;
        }

        const std::string filename = options.output.u8string();
        if (options.report.empty()) options.report = fs::u8path(filename + ".report.json");
        if (options.method == "global") options.iterationLog = fs::u8path(filename + ".iterations.csv");
        if (!options.initialMethod.empty()) options.initialOutput = fs::u8path(filename + ".initial.pl");
    }

    Options parseOptions(const std::vector<std::string>& arguments) {
        Options options;
        std::set<std::string> seen;
        for (std::size_t i = 1; i < arguments.size(); ++i) {
            const std::string& key = arguments[i];
            if (key == "--legalize" || key == "--progress") {
                if (!seen.insert(key).second) throw std::invalid_argument("Repeated option: " + key);
                if (key == "--legalize") options.legalize = true;
                else options.progress = true;
                continue;
            }
            if (key != "--input-dir" && key != "--benchmark" && key != "--method" && key != "--initial"
                && key != "--seed" && key != "--output" && key != "--output-dir"
                && key != "--report" && key != "--groups"
                && key != "--plot" && key != "--violations" && key != "--gds")
                throw std::invalid_argument("Unknown option: " + key);
            if (!seen.insert(key).second) throw std::invalid_argument("Repeated option: " + key);
            if (++i == arguments.size()) throw std::invalid_argument("Missing value for " + key);
            const std::string& value = arguments[i];
            if (value.empty()) throw std::invalid_argument("Empty value for " + key);
            if (key == "--input-dir") options.inputDirectory = value;
            else if (key == "--benchmark") options.benchmark = value;
            else if (key == "--method") options.method = value;
            else if (key == "--initial") options.initialMethod = value;
            else if (key == "--output") options.output = fs::u8path(value);
            else if (key == "--output-dir") options.outputDirectory = fs::u8path(value);
            else if (key == "--report") options.report = fs::u8path(value);
            else if (key == "--groups") options.groups = fs::u8path(value);
            else if (key == "--plot") options.plot = fs::u8path(value);
            else if (key == "--violations") options.violations = fs::u8path(value);
            else if (key == "--gds") options.gds = fs::u8path(value);
            else {
                const auto converted = std::from_chars(value.data(), value.data() + value.size(), options.seed);
                if (converted.ec != std::errc{} || converted.ptr != value.data() + value.size())
                    throw std::invalid_argument("Seed must be an unsigned 32-bit integer");
            }
        }
        if (options.inputDirectory.empty() || options.benchmark.empty())
            throw std::invalid_argument("--input-dir and --benchmark are required");
        if (options.benchmark == "." || options.benchmark == ".."
            || options.benchmark.find_first_of("/\\\r\n") != std::string::npos)
            throw std::invalid_argument("--benchmark must be a name without path separators");
        if (!isInitialMethod(options.method) && options.method != "global")
            throw std::invalid_argument("Unsupported method: " + options.method + " (use random, cluster, quadratic or global)");
        if (!options.initialMethod.empty() && (options.method != "global" || !isInitialMethod(options.initialMethod)))
            throw std::invalid_argument("--initial random|cluster|quadratic requires --method global");
        if (!options.groups.empty() && options.method != "cluster" && options.initialMethod != "cluster")
            throw std::invalid_argument("--groups requires cluster initialization");
        if (!options.violations.empty() && !options.legalize)
            throw std::invalid_argument("--violations requires --legalize");
        setOutputPaths(options);
        return options;
    }

    bool sameFile(const fs::path& a, const fs::path& b) {
        if (fs::exists(a) && fs::exists(b) && fs::equivalent(a, b)) return true;
        const auto first = fs::weakly_canonical(fs::absolute(a));
        const auto second = fs::weakly_canonical(fs::absolute(b));
#ifdef _WIN32
        const int comparison = CompareStringOrdinal(first.generic_wstring().c_str(), -1,
            second.generic_wstring().c_str(), -1, TRUE);
        if (!comparison) throw std::runtime_error("Cannot compare Windows output paths");
        return comparison == CSTR_EQUAL;
#else
        return first == second;
#endif
    }

    // 所有会写入的文件集中列出，便于统一做「互不覆盖 / 不覆盖输入」检查。
    std::vector<fs::path> allOutputs(const Options& options) {
        std::vector<fs::path> targets{ options.output, options.report };
        if (!options.groups.empty()) targets.push_back(options.groups);
        if (!options.initialOutput.empty()) targets.push_back(options.initialOutput);
        if (!options.iterationLog.empty()) targets.push_back(options.iterationLog);
        if (!options.plot.empty()) targets.push_back(options.plot);
        if (!options.violations.empty()) targets.push_back(options.violations);
        if (!options.gds.empty()) targets.push_back(options.gds);
        return targets;
    }

    void checkDistinctOutputs(const Options& options) {
        const auto targets = allOutputs(options);
        for (std::size_t i = 0; i < targets.size(); ++i)
            for (std::size_t j = i + 1; j < targets.size(); ++j)
                if (sameFile(targets[i], targets[j]))
                    throw std::invalid_argument("Output files must be distinct: "
                        + targets[i].u8string() + " / " + targets[j].u8string());
    }

    void prepareOutput(const Options& options) {
        const std::vector<fs::path> targets = allOutputs(options);
#ifdef _WIN32
        for (const auto& target : targets) {
            for (const auto& component : target.relative_path()) {
                const auto name = component.wstring();
                if (name.empty() || name == L"." || name == L"..") continue;
                if (name.back() == L' ' || name.back() == L'.' || name.find(L':') != std::wstring::npos)
                    throw std::invalid_argument("Ambiguous Windows output path: " + target.u8string());
            }
        }
#endif
        checkDistinctOutputs(options);
        for (const char* extension : { ".nodes", ".pl", ".scl", ".nets", ".aux", ".wts" }) {
            const fs::path source = fs::u8path(options.inputDirectory)
                / fs::u8path(options.benchmark + extension);
            for (const auto& target : targets) {
                if (sameFile(source, target))
                    throw std::invalid_argument("Output would overwrite an input file: " + source.u8string());
            }
        }
        for (const auto& target : targets) {
            if (fs::is_directory(target)) throw std::invalid_argument("Output is a directory: " + target.u8string());
            if (target.has_parent_path()) fs::create_directories(target.parent_path());
        }
        (void)outputFileName(options.output);
        if (!options.initialOutput.empty()) (void)outputFileName(options.initialOutput);
    }

    std::string jsonString(const std::string& value) {
        std::ostringstream escaped;
        escaped << '"';
        for (const unsigned char c : value) {
            if (c == '"' || c == '\\') escaped << '\\' << char(c);
            else if (c < 0x20) escaped << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << int(c);
            else escaped << char(c);
        }
        escaped << '"';
        return escaped.str();
    }

    struct LegalizeSummary {
        bool enabled = false;
        bool beforeLegal = false;
        bool afterLegal = false;
        LegalReport before;
        LegalReport after;
        Legalizer::Stats stats;
    };

    void showProgress(const Options& options, const std::string& message) {
        if (options.progress) std::cout << "[进度] " << message << std::endl;
    }

    void runInitialPlacement(const std::string& method, const Options& options,
        const initial_place::LoadedCircuit& circuit, MyPlacer& placer,
        std::vector<std::size_t>& groupIds, std::vector<QuadraticSolveStats>& solves) {
        if (method == "cluster") {
            placer.clusterPlace(circuit.region, options.seed, options.groups.empty() ? nullptr : &groupIds);
        } else if (method == "quadratic") {
            try {
                placer.quadraticPlace(circuit.region, &solves);
            } catch (const std::exception& error) {
                throw std::runtime_error(options.benchmark + ": " + error.what());
            }
        } else {
            placer.randomPlace(circuit.region, options.seed);
        }
    }

    // 主线布局器统一写 center，支线(legalizer / plot / GDS)读 ll。
    // 在把数据交给支线之前同步一次，保证两种坐标表示始终一致。
    void syncLowerLeft(PlaceData& db) {
        for (const std::vector<Module*>* group : {&db.Nodes, &db.Terminals})
            for (Module* module : *group)
                if (module) module->syncLLFromCenter();
    }

    void writeReport(const Options& options, const initial_place::LoadedCircuit& circuit,
        const initial_place::PlacementReport& result, double milliseconds,
        const std::vector<QuadraticSolveStats>& quadraticSolves,
        const GlobalPlacementStats* globalStats,
        const std::string& parserMessages,
        const LegalizeSummary* legal) {
        std::ofstream out(options.report);
        if (!out) throw std::runtime_error("Cannot open report: " + options.report.u8string());
        out.imbue(std::locale::classic());
        out << std::setprecision(std::numeric_limits<double>::max_digits10);
        out << "{\n  \"benchmark\": " << jsonString(options.benchmark)
            << ",\n  \"method\": " << jsonString(options.method)
            << ",\n  \"seed\": " << options.seed
            << ",\n  \"parser_revision\": " << jsonString(initial_place::kParserRevision)
#ifdef _WIN32
            << ",\n  \"platform\": \"Windows\""
#else
            << ",\n  \"platform\": \"Linux/Unix\""
#endif
#ifdef __VERSION__
            << ",\n  \"compiler\": " << jsonString(__VERSION__)
#else
            << ",\n  \"compiler\": \"MSVC\""
#endif
            << ",\n  \"input_directory\": " << jsonString(fs::absolute(fs::u8path(options.inputDirectory)).u8string())
            << ",\n  \"parser_messages\": " << jsonString(parserMessages)
            << ",\n  \"output_file\": " << jsonString(fs::absolute(options.output).u8string())
            << ",\n  \"core_bounds\": [" << circuit.region.xmin << ", " << circuit.region.ymin
            << ", " << circuit.region.xmax << ", " << circuit.region.ymax << ']'
            << ",\n  \"total_modules\": " << result.totalModules
            << ",\n  \"movable_modules\": " << result.movableModules
            << ",\n  \"fixed_modules\": " << result.fixedModules
            << ",\n  \"nets\": " << circuit.db.Nets.size()
            << ",\n  \"pins\": " << circuit.db.Pins.size()
            << ",\n  \"rows\": " << circuit.db.SiteRows.size()
            << ",\n  \"out_of_bounds\": " << result.outOfBounds
            << ",\n  \"fixed_changed\": " << result.fixedChanged
            << ",\n  \"invalid_modules\": " << result.invalidModules
            << ",\n  \"hpwl\": " << result.hpwl
            << ",\n  \"placement_milliseconds\": " << milliseconds;
        if (!quadraticSolves.empty()) {
            out << ",\n  \"quadratic_solves\": [";
            for (std::size_t i = 0; i < quadraticSolves.size(); ++i) {
                const auto& solve = quadraticSolves[i];
                if (i != 0) out << ',';
                out << "\n    {\"round\": " << solve.round << ", \"axis\": \"" << solve.axis << '"'
                    << ", \"triplets\": " << solve.triplets
                    << ", \"stored_coefficients\": " << solve.storedCoefficients
                    << ", \"iterations\": " << solve.iterations << ", \"residual\": " << solve.residual
                    << ", \"assembly_milliseconds\": " << solve.assemblyMilliseconds
                    << ", \"solve_milliseconds\": " << solve.solveMilliseconds << '}';
            }
            if (!quadraticSolves.empty()) out << "\n  ";
            out << ']';
        }
        if (!options.initialMethod.empty()) {
            out << ",\n  \"initial_method\": " << jsonString(options.initialMethod)
                << ",\n  \"initial_placement_file\": "
                << jsonString(fs::absolute(options.initialOutput).u8string());
        }
        if (globalStats) {
            out << ",\n  \"global_converged\": " << (globalStats->converged ? "true" : "false")
                << ",\n  \"global_iterations\": " << globalStats->iterations
                << ",\n  \"global_best_iteration\": " << globalStats->bestIteration
                << ",\n  \"global_initial_hpwl\": " << globalStats->initialHPWL
                << ",\n  \"global_final_hpwl\": " << globalStats->finalHPWL
                << ",\n  \"global_best_tau\": " << globalStats->bestTau
                << ",\n  \"global_iteration_log\": "
                << jsonString(fs::absolute(options.iterationLog).u8string());
        }
        if (legal && legal->enabled) {
            out << ",\n  \"legalize\": {"
                << "\n    \"before_legal\": " << (legal->beforeLegal ? "true" : "false")
                << ",\n    \"after_legal\": " << (legal->afterLegal ? "true" : "false")
                << ",\n    \"checked\": " << legal->after.checked
                << ",\n    \"before_off_row\": " << legal->before.offRowCnt
                << ",\n    \"before_misalign\": " << legal->before.misalignCnt
                << ",\n    \"before_out_of_row\": " << legal->before.outOfRowCnt
                << ",\n    \"before_movable_overlap_cells\": " << legal->before.mmOverlapCells
                << ",\n    \"before_fixed_overlap_cells\": " << legal->before.mfOverlapCells
                << ",\n    \"after_off_row\": " << legal->after.offRowCnt
                << ",\n    \"after_misalign\": " << legal->after.misalignCnt
                << ",\n    \"after_out_of_row\": " << legal->after.outOfRowCnt
                << ",\n    \"after_movable_overlap_cells\": " << legal->after.mmOverlapCells
                << ",\n    \"after_fixed_overlap_cells\": " << legal->after.mfOverlapCells
                << ",\n    \"legalized\": " << legal->stats.legalized
                << ",\n    \"overflow\": " << legal->stats.overflow
                << ",\n    \"sum_displacement\": " << legal->stats.sumDisp
                << ",\n    \"max_displacement\": " << legal->stats.maxDisp
                << "\n  }";
        }
        out << ",\n  \"overlaps_allowed\": "
            << ((legal && legal->enabled && legal->afterLegal) ? "false" : "true")
            << "\n}\n";
        out.close();
        if (!out) throw std::runtime_error("Failed to save report: " + options.report.u8string());
    }

    void writeGroups(const fs::path& path, const PlaceData& db, const std::vector<std::size_t>& ids) {
        std::ofstream out(path);
        if (!out) throw std::runtime_error("Cannot open group CSV: " + path.u8string());
        out.imbue(std::locale::classic());
        out << "module_name,cluster_id\n";
        std::size_t index = 0;
        for (const std::vector<Module*>* group : { &db.Nodes, &db.Terminals }) {
            for (const Module* module : *group) {
                if (module->isFixed) continue;
                out << '"';
                for (const char c : module->name) {
                    if (c == '"') out << '"';
                    out << c;
                }
                out << "\"," << ids.at(index++) << '\n';
            }
        }
        out.close();
        if (!out) throw std::runtime_error("Failed to save group CSV: " + path.u8string());
    }
}

int main(int argc, char** argv) {
    try {
        const auto arguments = utf8Arguments(argc, argv);
        if (arguments.size() == 2 && arguments[1] == "--help") { usage(std::cout); return 0; }
        if (arguments.size() == 1) { usage(std::cerr); return 2; }
        const Options options = parseOptions(arguments);
        prepareOutput(options);
        showProgress(options, "读取 Bookshelf 算例");
        initial_place::LoadedCircuit circuit;
        std::ostringstream parserMessages;
        {
            ParserLogCapture capture(parserMessages.rdbuf());
            circuit.load(options.inputDirectory, options.benchmark);
        }
        const auto before = initial_place::capturePlacement(circuit.db);
        MyPlacer placer(&circuit.db);
        std::vector<std::size_t> groupIds;
        std::vector<QuadraticSolveStats> quadraticSolves;
        GlobalPlacementStats globalStats;
        bool hasGlobalStats = false;

        const auto start = std::chrono::steady_clock::now();
        if (options.method == "global") {
            if (!options.initialMethod.empty()) {
                showProgress(options, "执行初始布局");
                std::cout << "Initial placement: " << options.initialMethod << '\n';
                runInitialPlacement(options.initialMethod, options, circuit, placer, groupIds, quadraticSolves);
                placer.writePl(outputFileName(options.initialOutput));
            }
            showProgress(options, "执行全局布局");
            GlobalPlacement gp;
            globalStats = gp.run(&circuit.db,
                                 outputFileName(options.iterationLog),
                                 options.seed, options.initialMethod.empty());
            hasGlobalStats = true;
        } else {
            showProgress(options, "执行初始布局");
            runInitialPlacement(options.method, options, circuit, placer, groupIds, quadraticSolves);
        }
        const auto finish = std::chrono::steady_clock::now();
        const double milliseconds = std::chrono::duration<double, std::milli>(finish - start).count();

        // 布局阶段只写 center；交接给支线前同步 ll。
        syncLowerLeft(circuit.db);

        auto report = initial_place::inspectPlacement(circuit.db, circuit.region, before);
        if (report.outOfBounds || report.fixedChanged || report.invalidModules)
            throw std::runtime_error("Placement validation failed; result was not exported");

        LegalizeSummary legal;
        if (options.legalize) {
            showProgress(options, "执行合法化与复查（大算例可能需要等待）");
            legal.enabled = true;
            legal.before = LegalChecker::check(&circuit.db, "before legalize", true);
            legal.beforeLegal = legal.before.legal();
            if (!options.violations.empty()) {
                if (!PlacementVisualizer::plotViolations(&circuit.db, legal.before.mfViolators,
                        outputFileName(options.violations)))
                    throw std::runtime_error("Failed to save violations image");
            }
            legal.stats = Legalizer::legalize(&circuit.db, true);
            if (legal.stats.overflow != 0)
                throw std::runtime_error("Legalization overflow: "
                    + std::to_string(legal.stats.overflow) + " cells could not be placed");
            legal.after = LegalChecker::check(&circuit.db, "after legalize", true);
            legal.afterLegal = legal.after.legal();
            if (!legal.afterLegal)
                throw std::runtime_error("Placement is still illegal after legalization; result was not exported");
            // 合法化会改写可动单元坐标，用最终布局重新做一次主线校验与统计。
            report = initial_place::inspectPlacement(circuit.db, circuit.region, before);
            if (report.outOfBounds || report.fixedChanged || report.invalidModules)
                throw std::runtime_error("Post-legalization placement validation failed; result was not exported");
        }

        showProgress(options, "导出布局、图像和报告");
        placer.writePl(outputFileName(options.output));
        checkDistinctOutputs(options);
        if (!options.plot.empty()) {
            const std::string title = options.benchmark
                + (options.legalize ? " | legalized" : " | placement");
            if (!PlacementVisualizer::plotImage(&circuit.db, outputFileName(options.plot),
                                                1600, title))
                throw std::runtime_error("Failed to save placement image");
        }
        if (!options.gds.empty()) {
            if (!PlacementVisualizer::writeGDS(&circuit.db, outputFileName(options.gds)))
                throw std::runtime_error("Failed to save GDSII");
        }
        if (!options.groups.empty()) {
            writeGroups(options.groups, circuit.db, groupIds);
            checkDistinctOutputs(options);
        }
        writeReport(options, circuit, report, milliseconds, quadraticSolves,
                    hasGlobalStats ? &globalStats : nullptr,
                    parserMessages.str(),
                    legal.enabled ? &legal : nullptr);
        if (options.progress) {
            std::ostringstream summary;
            summary.imbue(std::locale::classic());
            summary << "最终 HPWL " << std::fixed << std::setprecision(2) << report.hpwl;
            if (hasGlobalStats) {
                summary << " · 全局布局 " << globalStats.iterations << " 轮，密度溢出率 "
                        << std::setprecision(4) << globalStats.bestTau
                        << (globalStats.converged ? "（达标）" : "（未达标）");
            }
            showProgress(options, summary.str());
            if (legal.enabled)
                showProgress(options, "合法性通过：" + std::to_string(legal.stats.legalized)
                             + " 个可移动单元已放置，溢出 0");
        }
        std::cout << "SUCCESS: method=" << options.method << " seed=" << options.seed
                  << " modules=" << report.totalModules << " movable=" << report.movableModules
                  << " fixed=" << report.fixedModules << " HPWL=" << std::setprecision(15) << report.hpwl
                  << " placement_ms=" << milliseconds << '\n'
                  << "Placement: " << options.output.u8string() << '\n'
                  << "Report: " << options.report.u8string() << '\n';
        if (legal.enabled)
            std::cout << "Legalize: " << legal.stats.legalized << " placed, "
                      << legal.stats.overflow << " overflow, "
                      << (legal.afterLegal ? "LEGAL" : "ILLEGAL") << '\n';
        if (hasGlobalStats)
            std::cout << "Iteration log: " << options.iterationLog.u8string() << '\n';
        return 0;
    }
    catch (const std::exception& error) {
        std::cerr << "ERROR: " << error.what() << '\n';
        return 1;
    }
}
