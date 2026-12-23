using System.IO.Compression;
using System.Text;
using System.Text.Json;
using NexRT.Host;

namespace Rtos.Tools;

/// <summary>
/// Native AOT-compatible kernel line and branch coverage analyzer and CI gate.
/// Parses GCC <c>gcov -b -j -t</c> JSON (merging multiple <c>.gcda</c> files) and
/// <c>llvm-cov export</c> JSON without reflection or Python tooling.
/// </summary>
internal static class CoverageTool
{
    /// <summary>Aggregated line and branch execution counts for a single source file.</summary>
    internal sealed class FileCoverage
    {
        /// <summary>Normalized repository-relative source path.</summary>
        public string RelativePath { get; }

        /// <summary>Maximum/summed execution count per instrumented line number.</summary>
        public Dictionary<int, long> Lines { get; } = new();

        /// <summary>Maximum/summed execution count per (line, branch index).</summary>
        public Dictionary<(int Line, int Branch), long> Branches { get; } = new();

        /// <summary>Creates a coverage accumulator for <paramref name="relativePath"/>.</summary>
        /// <param name="relativePath">Repository-relative POSIX path.</param>
        public FileCoverage(string relativePath)
        {
            RelativePath = relativePath;
        }

        /// <summary>Returns the count of instrumented lines with count &gt; 0 and total instrumented lines.</summary>
        public (int Covered, int Total) LineTotals()
        {
            int covered = 0;
            foreach (var kv in Lines)
            {
                if (kv.Value > 0) covered++;
            }
            return (covered, Lines.Count);
        }

        /// <summary>Returns the count of branches with count &gt; 0 and total branches.</summary>
        public (int Covered, int Total) BranchTotals()
        {
            int covered = 0;
            foreach (var kv in Branches)
            {
                if (kv.Value > 0) covered++;
            }
            return (covered, Branches.Count);
        }

        /// <summary>Returns line coverage percentage (0..100; 100 if no lines).</summary>
        public double LinePercent()
        {
            var (c, t) = LineTotals();
            return t == 0 ? 100.0 : (100.0 * c / t);
        }

        /// <summary>Returns branch coverage percentage (0..100; 100 if no branches).</summary>
        public double BranchPercent()
        {
            var (c, t) = BranchTotals();
            return t == 0 ? 100.0 : (100.0 * c / t);
        }
    }

    /// <summary>CLI handler for <c>coverage</c>.</summary>
    /// <param name="options">CLI options: <c>--source-root</c>, <c>--build-dir</c> or <c>--json</c>, optional <c>--format</c>, <c>--targets</c>, <c>--min-line</c>, <c>--min-branch</c>, <c>--gcov</c>, <c>--out</c>.</param>
    /// <returns>Zero when all target files meet thresholds; one otherwise.</returns>
    public static async Task<int> RunCommand(Dictionary<string, string> options)
    {
        var sourceRoot = Path.GetFullPath(options.GetValueOrDefault("source-root", Directory.GetCurrentDirectory()));
        var targetsArg = options.GetValueOrDefault("targets", "src/kernel.cpp,src/sync.cpp,src/mutex.cpp");
        var targets = targetsArg.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries)
            .Select(NormalizePath)
            .Distinct(StringComparer.Ordinal)
            .ToArray();
        if (targets.Length == 0) throw new ArgumentException("At least one target file is required in --targets.");

        var minLine = double.Parse(options.GetValueOrDefault("min-line", "0"), System.Globalization.CultureInfo.InvariantCulture);
        var minBranch = double.Parse(options.GetValueOrDefault("min-branch", "0"), System.Globalization.CultureInfo.InvariantCulture);
        var format = options.GetValueOrDefault("format", "auto").ToLowerInvariant();
        if (format is not ("auto" or "gcov" or "llvm-cov"))
            throw new ArgumentException($"Unsupported --format '{format}'. Expected auto, gcov, or llvm-cov.");

        var map = new Dictionary<string, FileCoverage>(StringComparer.Ordinal);
        foreach (var t in targets) map[t] = new FileCoverage(t);

        if (options.TryGetValue("json", out var jsonPath) && !string.IsNullOrWhiteSpace(jsonPath))
        {
            var payload = ReadTextPossiblyGzipped(jsonPath);
            MergeJsonPayload(payload, format, sourceRoot, map);
        }
        else if (options.TryGetValue("build-dir", out var buildDir) && !string.IsNullOrWhiteSpace(buildDir))
        {
            var gcovExe = options.GetValueOrDefault("gcov", "gcov");
            var fullBuild = Path.GetFullPath(buildDir);
            if (!Directory.Exists(fullBuild)) throw new DirectoryNotFoundException($"Build directory not found: {fullBuild}");
            var gcdaFiles = Directory.EnumerateFiles(fullBuild, "*.gcda", SearchOption.AllDirectories)
                .OrderBy(p => p, StringComparer.Ordinal)
                .ToArray();
            if (gcdaFiles.Length == 0)
                throw new InvalidOperationException($"No .gcda coverage files found under {fullBuild}. Run instrumented tests first.");

            int parsed = 0;
            foreach (var gcda in gcdaFiles)
            {
                var start = new System.Diagnostics.ProcessStartInfo(gcovExe)
                {
                    UseShellExecute = false,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    CreateNoWindow = true,
                    WorkingDirectory = Path.GetDirectoryName(gcda) ?? fullBuild
                };
                start.ArgumentList.Add("-b");
                start.ArgumentList.Add("-j");
                start.ArgumentList.Add("-t");
                start.ArgumentList.Add(gcda);
                var result = await HostProcess.Run(start, TimeSpan.FromSeconds(60));
                if (result.TimedOut || result.OutputLimit || result.IoError is not null || result.ExitCode != 0)
                    continue;
                var jsonStart = result.Output.IndexOf('{');
                if (jsonStart < 0) continue;
                var jsonText = result.Output[jsonStart..];
                MergeJsonPayload(jsonText, "gcov", sourceRoot, map);
                parsed++;
            }
            if (parsed == 0)
                throw new InvalidOperationException($"gcov produced no JSON coverage data from {gcdaFiles.Length} .gcda file(s).");
        }
        else
        {
            throw new ArgumentException("Specify either --build-dir or --json.");
        }

        var report = FormatReport(targets, map, minLine, minBranch, out var passed);
        Console.Write(report);
        if (options.TryGetValue("out", out var outPath) && !string.IsNullOrWhiteSpace(outPath))
        {
            var dir = Path.GetDirectoryName(Path.GetFullPath(outPath));
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            File.WriteAllText(outPath, report, new UTF8Encoding(false));
        }
        return passed ? 0 : 1;
    }

    /// <summary>Parses a single gcov or llvm-cov JSON document and merges matching target files into <paramref name="map"/>.</summary>
    internal static void MergeJsonPayload(string jsonText, string format, string sourceRoot, Dictionary<string, FileCoverage> map)
    {
        using var doc = JsonDocument.Parse(jsonText);
        var root = doc.RootElement;
        if (format == "auto")
        {
            format = root.TryGetProperty("files", out _) ? "gcov" :
                     root.TryGetProperty("data", out _) ? "llvm-cov" :
                     throw new InvalidDataException("Unrecognized coverage JSON format.");
        }
        if (format == "gcov")
        {
            ParseGcovJson(root, sourceRoot, map);
        }
        else
        {
            ParseLlvmCovJson(root, sourceRoot, map);
        }
    }

    /// <summary>Merges GCC gcov JSON (<c>files[].lines[]</c> and <c>branches[]</c>).</summary>
    private static void ParseGcovJson(JsonElement root, string sourceRoot, Dictionary<string, FileCoverage> map)
    {
        if (!root.TryGetProperty("files", out var files) || files.ValueKind != JsonValueKind.Array) return;
        foreach (var file in files.EnumerateArray())
        {
            if (!file.TryGetProperty("file", out var fProp)) continue;
            var matched = MatchTarget(fProp.GetString() ?? "", sourceRoot, map);
            if (matched is null) continue;
            if (!file.TryGetProperty("lines", out var lines) || lines.ValueKind != JsonValueKind.Array) continue;

            foreach (var line in lines.EnumerateArray())
            {
                if (!line.TryGetProperty("line_number", out var lnProp) || !line.TryGetProperty("count", out var cntProp)) continue;
                var lineNo = lnProp.GetInt32();
                var count = cntProp.GetInt64();
                // Sum counts across distinct test binaries that executed this line.
                matched.Lines[lineNo] = matched.Lines.TryGetValue(lineNo, out var prev) ? prev + count : count;

                if (line.TryGetProperty("branches", out var branches) && branches.ValueKind == JsonValueKind.Array)
                {
                    int bIdx = 0;
                    foreach (var br in branches.EnumerateArray())
                    {
                        if (br.TryGetProperty("fallthrough", out _) &&
                            br.TryGetProperty("throw", out var thrProp) &&
                            thrProp.GetBoolean())
                        {
                            // Skip compiler-synthesized exception-unwind edges (firmware builds with -fno-exceptions).
                            bIdx++;
                            continue;
                        }
                        if (!br.TryGetProperty("count", out var bcProp)) { bIdx++; continue; }
                        var bCount = bcProp.GetInt64();
                        var key = (lineNo, bIdx++);
                        matched.Branches[key] = matched.Branches.TryGetValue(key, out var bPrev) ? bPrev + bCount : bCount;
                    }
                }
            }
        }
    }

    /// <summary>Merges <c>llvm-cov export</c> JSON (<c>data[].files[].segments</c> and <c>branches</c>).</summary>
    private static void ParseLlvmCovJson(JsonElement root, string sourceRoot, Dictionary<string, FileCoverage> map)
    {
        if (!root.TryGetProperty("data", out var data) || data.ValueKind != JsonValueKind.Array) return;
        foreach (var entry in data.EnumerateArray())
        {
            if (!entry.TryGetProperty("files", out var files) || files.ValueKind != JsonValueKind.Array) continue;
            foreach (var file in files.EnumerateArray())
            {
                if (!file.TryGetProperty("filename", out var fnProp)) continue;
                var matched = MatchTarget(fnProp.GetString() ?? "", sourceRoot, map);
                if (matched is null) continue;

                if (file.TryGetProperty("segments", out var segs) && segs.ValueKind == JsonValueKind.Array)
                {
                    foreach (var seg in segs.EnumerateArray())
                    {
                        if (seg.GetArrayLength() < 4) continue;
                        var lineNo = seg[0].GetInt32();
                        var count = seg[2].GetInt64();
                        var hasCount = seg[3].GetBoolean();
                        if (!hasCount) continue;
                        matched.Lines[lineNo] = matched.Lines.TryGetValue(lineNo, out var prev) ? prev + count : count;
                    }
                }

                if (file.TryGetProperty("branches", out var branches) && branches.ValueKind == JsonValueKind.Array)
                {
                    int bIdx = 0;
                    foreach (var br in branches.EnumerateArray())
                    {
                        if (br.GetArrayLength() < 6) continue;
                        var lineNo = br[0].GetInt32();
                        var trueCount = br[4].GetInt64();
                        var falseCount = br[5].GetInt64();
                        var kT = (lineNo, bIdx++);
                        var kF = (lineNo, bIdx++);
                        matched.Branches[kT] = matched.Branches.TryGetValue(kT, out var pT) ? pT + trueCount : trueCount;
                        matched.Branches[kF] = matched.Branches.TryGetValue(kF, out var pF) ? pF + falseCount : falseCount;
                    }
                }
            }
        }
    }

    /// <summary>Formats a human-readable coverage summary table and checks line/branch floors.</summary>
    internal static string FormatReport(string[] targets, Dictionary<string, FileCoverage> map,
                                        double minLine, double minBranch, out bool passed)
    {
        var sb = new StringBuilder();
        passed = true;
        sb.AppendLine("Kernel Coverage Report");
        sb.AppendLine("File                 | Lines              | Branches           | Status");
        sb.AppendLine("---------------------+--------------------+--------------------+-------");
        foreach (var target in targets)
        {
            var fc = map[target];
            var (lc, lt) = fc.LineTotals();
            var (bc, bt) = fc.BranchTotals();
            var lp = fc.LinePercent();
            var bp = fc.BranchPercent();
            var ok = lt > 0 && lp + 1e-9 >= minLine && bp + 1e-9 >= minBranch;
            if (!ok) passed = false;
            sb.AppendLine($"{target,-20} | {lc,4}/{lt,-4} ({lp,6:F2}%) | {bc,4}/{bt,-4} ({bp,6:F2}%) | {(ok ? "PASS" : "FAIL")}");
        }
        sb.AppendLine($"Thresholds: min-line={minLine:F2}%, min-branch={minBranch:F2}%");

        foreach (var target in targets)
        {
            var fc = map[target];
            var missedLines = fc.Lines.Where(kv => kv.Value == 0).Select(kv => kv.Key).OrderBy(x => x).Take(15).ToArray();
            var missedBranches = fc.Branches.Where(kv => kv.Value == 0).Select(kv => kv.Key.Line).Distinct().OrderBy(x => x).Take(15).ToArray();
            if (missedLines.Length > 0)
                sb.AppendLine($"  [{target}] uncovered lines (first {missedLines.Length}): {string.Join(", ", missedLines)}");
            if (missedBranches.Length > 0)
                sb.AppendLine($"  [{target}] lines with untaken branches (first {missedBranches.Length}): {string.Join(", ", missedBranches)}");
        }
        return sb.ToString();
    }

    /// <summary>Self-test validating gcov multi-file merge, llvm-cov parsing, and threshold pass/fail logic.</summary>
    public static void Check()
    {
        var map = new Dictionary<string, FileCoverage>(StringComparer.Ordinal)
        {
            ["src/mutex.cpp"] = new("src/mutex.cpp")
        };
        const string gcov1 = """
        {"files":[{"file":"src/mutex.cpp","lines":[
          {"line_number":10,"count":2,"branches":[{"count":2,"fallthrough":true,"throw":false},{"count":0,"fallthrough":false,"throw":false}]},
          {"line_number":11,"count":0,"branches":[]}
        ]}]}
        """;
        const string gcov2 = """
        {"files":[{"file":"/repo/src/mutex.cpp","lines":[
          {"line_number":10,"count":1,"branches":[{"count":0,"fallthrough":true,"throw":false},{"count":1,"fallthrough":false,"throw":false}]},
          {"line_number":11,"count":3,"branches":[]}
        ]}]}
        """;
        MergeJsonPayload(gcov1, "auto", "/repo", map);
        MergeJsonPayload(gcov2, "gcov", "/repo", map);
        _ = FormatReport(["src/mutex.cpp"], map, 100.0, 100.0, out var ok100);
        if (!ok100) throw new InvalidOperationException("CoverageTool self-test failed: merged gcov should hit 100%/100%.");

        var llvmMap = new Dictionary<string, FileCoverage>(StringComparer.Ordinal)
        {
            ["src/sync.cpp"] = new("src/sync.cpp")
        };
        const string llvmJson = """
        {"data":[{"files":[{"filename":"/repo/src/sync.cpp",
          "segments":[[1,1,5,true,false,false],[2,1,0,true,false,false]],
          "branches":[[1,1,1,10,5,0]]
        }]}]}
        """;
        MergeJsonPayload(llvmJson, "auto", "/repo", llvmMap);
        _ = FormatReport(["src/sync.cpp"], llvmMap, 50.0, 50.0, out var llvmOk);
        _ = FormatReport(["src/sync.cpp"], llvmMap, 80.0, 80.0, out var llvmFail);
        if (!llvmOk || llvmFail)
            throw new InvalidOperationException("CoverageTool self-test failed: llvm-cov threshold check mismatch.");
    }

    private static FileCoverage? MatchTarget(string rawPath, string sourceRoot, Dictionary<string, FileCoverage> map)
    {
        var norm = NormalizePath(rawPath);
        if (map.TryGetValue(norm, out var direct)) return direct;
        var normRoot = NormalizePath(sourceRoot).TrimEnd('/') + "/";
        if (norm.StartsWith(normRoot, StringComparison.Ordinal))
        {
            var rel = norm[normRoot.Length..];
            if (map.TryGetValue(rel, out var relMatch)) return relMatch;
        }
        foreach (var kv in map)
        {
            if (norm.EndsWith("/" + kv.Key, StringComparison.Ordinal)) return kv.Value;
        }
        return null;
    }

    private static string NormalizePath(string path) => path.Replace('\\', '/');

    private static string ReadTextPossiblyGzipped(string path)
    {
        if (path.EndsWith(".gz", StringComparison.OrdinalIgnoreCase))
        {
            using var fs = File.OpenRead(path);
            using var gz = new GZipStream(fs, CompressionMode.Decompress);
            using var sr = new StreamReader(gz, Encoding.UTF8);
            return sr.ReadToEnd();
        }
        return File.ReadAllText(path, Encoding.UTF8);
    }
}
