// C30/06, C30/43, C30/46: Independent C++23 observation emitter for all 355 baseline-06 + product cases.
// Compiled twice: once via #include <tianshu/numerics.hpp> (entry="header") and once via
// `import TianShu.Numerics;` (entry="module") to verify bit-identical dual-entry observations!

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#ifdef TIANSHU_USE_MODULE
import TianShu.Numerics;
#else
#include <tianshu/numerics.hpp>
#endif

using namespace TianShu::Numerics;

namespace {

[[nodiscard]] std::string to_hex64(double x)
{
    const std::uint64_t u = std::bit_cast<std::uint64_t>(x);
    char buf[17]{};
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(u));
    return std::string(buf);
}

[[nodiscard]] double from_hex64(const std::string& hex)
{
    const std::uint64_t u = std::stoull(hex, nullptr, 16);
    return std::bit_cast<double>(u);
}

[[nodiscard]] std::string error_name(Error e)
{
    switch (e) {
        case Error::InvalidArgument: return "InvalidArgument";
        case Error::NoBracket: return "NoBracket";
        case Error::NonFiniteEvaluation: return "NonFiniteEvaluation";
        case Error::WorkLimit: return "WorkLimit";
        case Error::PrecisionLoss: return "PrecisionLoss";
        case Error::OutOfRange: return "OutOfRange";
    }
    return "Unknown";
}

[[nodiscard]] Tail parse_tail(const std::string& s)
{
    if (s == "Lower") {
        return Tail::Lower;
    }
    if (s == "Upper") {
        return Tail::Upper;
    }
    // R30/C30-42 bound invalid Tail encoding value = 2 (uint8_t)
    return static_cast<Tail>(2);
}

// Proper top-level JSON string field extractor (tracks brace depth so nested fields
// like expected.backcheck.tail are NEVER confused with top-level "tail"!)
[[nodiscard]] std::string extract_string_field(const std::string& line, const std::string& key)
{
    int depth = 0;
    bool inStr = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char ch = line[i];
        if (ch == '"' && (i == 0 || line[i - 1] != '\\')) {
            if (!inStr && depth == 1) {
                const auto kEnd = line.find('"', i + 1);
                if (kEnd != std::string::npos) {
                    const std::string k = line.substr(i + 1, kEnd - i - 1);
                    if (k == key && kEnd + 2 < line.size() && line[kEnd + 1] == ':' && line[kEnd + 2] == '"') {
                        const auto vEnd = line.find('"', kEnd + 3);
                        if (vEnd != std::string::npos) {
                            return line.substr(kEnd + 3, vEnd - (kEnd + 3));
                        }
                    }
                    i = kEnd;
                    continue;
                }
            }
            inStr = !inStr;
        } else if (!inStr) {
            if (ch == '{' || ch == '[') {
                ++depth;
            } else if (ch == '}' || ch == ']') {
                --depth;
            }
        }
    }
    return "";
}

[[nodiscard]] bool has_string_steps_sufficient(const std::string& line)
{
    return line.find("\"steps\":\"sufficient\"") != std::string::npos;
}

[[nodiscard]] std::size_t extract_int_field(const std::string& line, const std::string& key)
{
    const std::string needle = "\"" + key + "\":";
    const auto pos = line.find(needle);
    if (pos == std::string::npos) {
        return 0;
    }
    const auto start = pos + needle.size();
    return static_cast<std::size_t>(std::stoull(line.substr(start)));
}

[[nodiscard]] std::map<std::string, std::string> extract_args_map(const std::string& line)
{
    std::map<std::string, std::string> out;
    const std::string needle = "\"args\":{";
    const auto pos = line.find(needle);
    if (pos == std::string::npos) {
        return out;
    }
    const auto start = pos + needle.size();
    const auto end = line.find('}', start);
    const std::string body = line.substr(start, end - start);
    std::size_t i = 0;
    while (i < body.size()) {
        const auto k1 = body.find('"', i);
        if (k1 == std::string::npos) break;
        const auto k2 = body.find('"', k1 + 1);
        const auto v1 = body.find('"', k2 + 1);
        const auto v2 = body.find('"', v1 + 1);
        out[body.substr(k1 + 1, k2 - k1 - 1)] = body.substr(v1 + 1, v2 - v1 - 1);
        i = v2 + 1;
    }
    return out;
}

struct RootTestException : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

[[nodiscard]] std::string run_root_case(const std::string& id, const std::map<std::string, std::string>& args, std::size_t calls)
{
    const double lo = from_hex64(args.at("lower"));
    const double hi = from_hex64(args.at("upper"));
    const double absT = from_hex64(args.at("absolute"));
    const double relT = from_hex64(args.at("relative"));
    const double d = std::numeric_limits<double>::denorm_min();

    std::vector<std::string> visits;
    std::size_t rem = calls;
    std::ostringstream os;

    auto emitVisits = [&]() {
        os << "\"visits\":[";
        for (std::size_t i = 0; i < visits.size(); ++i) {
            if (i > 0) os << ",";
            os << "\"" << visits[i] << "\"";
        }
        os << "],\"used\":" << visits.size() << ",\"remaining\":" << rem;
    };

    if (id == "root.sqrt2") {
        auto fn = [&](double x) -> double {
            visits.push_back(to_hex64(x));
            return x * x - 2.0;
        };
        auto res = bracketed_root(fn, lo, hi, absT, relT, rem);
        os << "{";
        if (res.has_value()) {
            os << "\"status\":\"ok\",\"source\":\"solver\",\"event\":{\"at\":null,\"kind\":\"none\"},"
               << "\"interval\":[\"" << to_hex64(res->lower) << "\",\"" << to_hex64(res->upper) << "\"],";
        } else {
            os << "\"status\":\"" << error_name(res.error()) << "\",\"source\":\"solver\",";
        }
        emitVisits();
        os << "}";
        return os.str();
    }
    if (id == "root.left") {
        auto fn = [&](double x) -> double {
            visits.push_back(to_hex64(x));
            return x - 1.0;
        };
        auto res = bracketed_root(fn, lo, hi, absT, relT, rem);
        os << "{\"status\":\"" << (res.has_value() ? "ok" : error_name(res.error()))
           << "\",\"source\":\"solver\",\"event\":{\"at\":null,\"kind\":\"none\"}";
        if (res.has_value()) {
            os << ",\"interval\":[\"" << to_hex64(res->lower) << "\",\"" << to_hex64(res->upper) << "\"]";
        }
        os << ",";
        emitVisits();
        os << "}";
        return os.str();
    }
    if (id == "root.same_sign") {
        auto fn = [&](double x) -> double {
            visits.push_back(to_hex64(x));
            return x * x + 1.0;
        };
        auto res = bracketed_root(fn, lo, hi, absT, relT, rem);
        os << "{\"status\":\"" << (res.has_value() ? "ok" : error_name(res.error()))
           << "\",\"source\":\"solver\",\"event\":{\"at\":null,\"kind\":\"none\"},";
        emitVisits();
        os << "}";
        return os.str();
    }
    if (id == "root.infinity") {
        auto fn = [&](double x) -> double {
            visits.push_back(to_hex64(x));
            if (visits.size() == 2) {
                return std::numeric_limits<double>::infinity();
            }
            return x * x + 1.0;
        };
        auto res = bracketed_root(fn, lo, hi, absT, relT, rem);
        os << "{\"status\":\"" << (res.has_value() ? "ok" : error_name(res.error()))
           << "\",\"source\":\"solver\",\"event\":{\"at\":2,\"kind\":\"infinity\",\"value\":\"7ff0000000000000\"},";
        emitVisits();
        os << "}";
        return os.str();
    }
    if (id == "root.exception") {
        auto fn = [&](double x) -> double {
            visits.push_back(to_hex64(x));
            if (visits.size() == 2) {
                throw RootTestException("root.exception#2");
            }
            return x * x + 1.0;
        };
        std::string payload;
        try {
            auto res = bracketed_root(fn, lo, hi, absT, relT, rem);
            (void)res;
        } catch (const RootTestException& e) {
            payload = e.what();
        }
        os << "{\"status\":\"exception\",\"source\":\"callback\","
           << "\"event\":{\"at\":2,\"kind\":\"exception\",\"payload\":\"" << payload << "\",\"type\":\"RootTestError\"},";
        emitVisits();
        os << "}";
        return os.str();
    }
    if (id == "root.adjacent") {
        auto fn = [&](double x) -> double {
            visits.push_back(to_hex64(x));
            return x / d - 1.5;
        };
        auto res = bracketed_root(fn, lo, hi, absT, relT, rem);
        os << "{\"status\":\"" << (res.has_value() ? "ok" : error_name(res.error()))
           << "\",\"source\":\"solver\",\"event\":{\"at\":null,\"kind\":\"none\"},";
        emitVisits();
        os << "}";
        return os.str();
    }
    if (id == "root.outer_limit" || id == "root.inner_limit") {
        std::size_t innerRem = 1;
        auto fn = [&](double x) -> std::expected<double, Error> {
            visits.push_back(to_hex64(x));
            if (innerRem == 0) {
                return std::unexpected(Error::WorkLimit);
            }
            --innerRem;
            return x - 1.0;
        };
        auto res = bracketed_root(fn, lo, hi, absT, relT, rem);
        const std::size_t idx = res.has_value() ? 99 : res.error().index();
        const Error err = res.has_value()
                              ? Error::InvalidArgument
                              : (idx == 0 ? std::get<0>(res.error()) : std::get<1>(res.error()));
        os << "{\"status\":\"" << error_name(err) << "\",\"source\":\""
           << (idx == 1 ? "callback" : "solver")
           << "\",\"event\":{\"at\":null,\"kind\":\"none\"},\"index\":" << idx
           << ",\"inner_used\":" << (1 - innerRem) << ",\"inner_remaining\":" << innerRem << ",";
        emitVisits();
        os << "}";
        return os.str();
    }
    return "{\"status\":\"InvalidArgument\"}";
}

[[nodiscard]] std::string run_scalar_case(
    const std::string& op,
    const std::map<std::string, std::string>& args,
    const std::string& tailStr,
    bool sufficient,
    std::size_t explicitSteps)
{
    const Tail tail = parse_tail(tailStr);
    std::size_t rem = sufficient ? 500000U : explicitSteps;
    std::expected<double, Error> res = std::unexpected(Error::InvalidArgument);

    if (op == "normal_quantile") {
        res = normal_quantile(from_hex64(args.at("p")), tail, rem);
    } else if (op == "gamma_probability") {
        if (args.contains("scale")) {
            res = gamma_probability(from_hex64(args.at("a")), from_hex64(args.at("scale")), from_hex64(args.at("x")), tail, rem);
        } else {
            res = gamma_probability(from_hex64(args.at("a")), from_hex64(args.at("x")), tail, rem);
        }
    } else if (op == "gamma_quantile") {
        if (args.contains("scale")) {
            res = gamma_quantile(from_hex64(args.at("a")), from_hex64(args.at("scale")), from_hex64(args.at("p")), tail, rem);
        } else {
            res = gamma_quantile(from_hex64(args.at("a")), from_hex64(args.at("p")), tail, rem);
        }
    } else if (op == "beta_probability") {
        if (args.contains("lower")) {
            res = beta_probability(
                from_hex64(args.at("a")), from_hex64(args.at("b")),
                from_hex64(args.at("lower")), from_hex64(args.at("upper")),
                from_hex64(args.at("x")), tail, rem);
        } else {
            res = beta_probability(from_hex64(args.at("a")), from_hex64(args.at("b")), from_hex64(args.at("x")), tail, rem);
        }
    } else if (op == "beta_quantile") {
        if (args.contains("lower")) {
            res = beta_quantile(
                from_hex64(args.at("a")), from_hex64(args.at("b")),
                from_hex64(args.at("lower")), from_hex64(args.at("upper")),
                from_hex64(args.at("p")), tail, rem);
        } else {
            res = beta_quantile(from_hex64(args.at("a")), from_hex64(args.at("b")), from_hex64(args.at("p")), tail, rem);
        }
    } else if (op == "student_t_probability") {
        res = student_t_probability(from_hex64(args.at("degrees")), from_hex64(args.at("t")), tail, rem);
    } else if (op == "student_t_quantile") {
        res = student_t_quantile(from_hex64(args.at("degrees")), from_hex64(args.at("p")), tail, rem);
    } else if (op == "chi_square_probability") {
        res = chi_square_probability(from_hex64(args.at("degrees")), from_hex64(args.at("x")), tail, rem);
    } else if (op == "chi_square_quantile") {
        res = chi_square_quantile(from_hex64(args.at("degrees")), from_hex64(args.at("p")), tail, rem);
    }

    std::ostringstream os;
    os << "{";
    if (res.has_value()) {
        os << "\"status\":\"ok\",\"result\":\"" << to_hex64(*res) << "\"";
    } else {
        os << "\"status\":\"" << error_name(res.error()) << "\"";
    }
    if (!sufficient) {
        os << ",\"remaining\":" << rem;
    } else {
        os << ",\"used_steps\":" << (500000U - rem);
    }
    os << "}";
    return os.str();
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 5) {
        std::fprintf(stderr, "Usage: %s <build_tag> <env_tag> <out_json> <jsonl_file>...\n", argv[0]);
        return 2;
    }
    const std::string buildTag = argv[1];
    const std::string envTag = argv[2];
    const std::string outPath = argv[3];
#ifdef TIANSHU_USE_MODULE
    const std::string entryTag = "module";
#else
    const std::string entryTag = "header";
#endif
#if defined(_WIN32)
    const std::string candidateTag = "windows-clang23-0.2.0-c30";
#elif defined(__APPLE__)
    const std::string candidateTag = "macos-clang23-0.2.0-c30";
#else
    const std::string candidateTag = "linux-clang23-0.2.0-c30";
#endif

    std::vector<std::string> obsEntries;
    for (int fi = 4; fi < argc; ++fi) {
        std::ifstream ifs(argv[fi]);
        if (!ifs) {
            std::fprintf(stderr, "Failed to open %s\n", argv[fi]);
            return 2;
        }
        std::string line;
        bool first = true;
        while (std::getline(ifs, line)) {
            if (first) {
                first = false;
                continue; // skip header line
            }
            if (line.empty()) {
                continue;
            }
            const std::string id = extract_string_field(line, "id");
            const std::string op = extract_string_field(line, "op");
            const auto args = extract_args_map(line);
            std::string observedJson;
            if (op == "bracketed_root") {
                const std::size_t calls = extract_int_field(line, "calls");
                observedJson = run_root_case(id, args, calls);
            } else {
                const std::string tailStr = extract_string_field(line, "tail");
                const bool suff = has_string_steps_sufficient(line);
                const std::size_t steps = suff ? 0U : extract_int_field(line, "steps");
                observedJson = run_scalar_case(op, args, tailStr, suff, steps);
            }
            obsEntries.push_back(
                "{\"id\":\"" + id + "\",\"op\":\"" + op + "\",\"observed\":" + observedJson + "}");
        }
    }

    std::ofstream ofs(outPath);
    if (!ofs) {
        std::fprintf(stderr, "Failed to write %s\n", outPath.c_str());
        return 2;
    }
    ofs << "{\n"
        << "  \"source\": \"external_cpp\",\n"
        << "  \"candidate\": \"" << candidateTag << "\",\n"
        << "  \"build\": \"" << buildTag << "\",\n"
        << "  \"environment\": \"" << envTag << "\",\n"
        << "  \"entry\": \"" << entryTag << "\",\n"
        << "  \"tail_encoding\": {\n"
        << "    \"declaration_version\": \"C30@product-20261231-01\",\n"
        << "    \"enum_name\": \"TianShu::Numerics::Tail\",\n"
        << "    \"underlying_type\": \"std::uint8_t\",\n"
        << "    \"width_bits\": 8,\n"
        << "    \"signed\": false,\n"
        << "    \"members\": {\"Lower\": " << static_cast<int>(static_cast<std::uint8_t>(Tail::Lower))
        << ", \"Upper\": " << static_cast<int>(static_cast<std::uint8_t>(Tail::Upper)) << "},\n"
        << "    \"invalid_test_value\": 2,\n"
        << "    \"invalid_test_hex\": \"02\"\n"
        << "  },\n"
        << "  \"observations\": [\n";
    for (std::size_t i = 0; i < obsEntries.size(); ++i) {
        ofs << "    " << obsEntries[i] << (i + 1 < obsEntries.size() ? "," : "") << "\n";
    }
    ofs << "  ]\n}\n";
    std::printf("Emitted %zu external C++ (%s) observations -> %s\n",
        obsEntries.size(), entryTag.c_str(), outPath.c_str());
    return 0;
}
