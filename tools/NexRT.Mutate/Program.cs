using System.Diagnostics;

namespace NexRT.Mutate;

/// <summary>
/// Describes a single deterministic source-level or RTL mutant used to measure
/// test-suite fault detection strength across NexRT's critical modules.
/// </summary>
/// <param name="Id">Unique short identifier for reporting (e.g., <c>STORAGE_HDR_CRC</c>).</param>
/// <param name="Suite">Logical suite name (<c>services2</c>, <c>lifecycle</c>, <c>storage</c>, <c>services</c>, <c>elf</c>, <c>script</c>, <c>monitor</c>, <c>rtl</c>, <c>kernel</c>, <c>cameo</c>, or <c>hw_sched_rtl</c>).</param>
/// <param name="RelativeFile">Path to the source or SystemVerilog file relative to the repository root.</param>
/// <param name="Target">Exact unique substring to replace in <paramref name="RelativeFile"/>.</param>
/// <param name="Replacement">Mutated substring representing a realistic defect.</param>
/// <param name="BuildTarget">CMake build target that must be rebuilt after applying the mutant.</param>
/// <param name="CtestRegex">CTest regex selecting only the tests that exercise the mutated unit.</param>
/// <param name="Description">Human-readable description of the injected defect.</param>
public sealed record MutantSpec(
    string Id,
    string Suite,
    string RelativeFile,
    string Target,
    string Replacement,
    string BuildTarget,
    string CtestRegex,
    string Description);

/// <summary>
/// Result of evaluating a single mutant against the project's build and test suite.
/// </summary>
public enum MutantOutcome
{
    /// <summary>The test suite caught the mutant via assertion failure or non-zero exit.</summary>
    Killed,
    /// <summary>The test suite caught the mutant because it hung / exceeded the execution timeout.</summary>
    KilledByTimeout,
    /// <summary>The mutant failed to compile (not counted as a runtime kill).</summary>
    BuildError,
    /// <summary>All selected tests passed despite the injected defect — test gap detected.</summary>
    Survived,
    /// <summary>The target anchor string was missing or ambiguous in the source file.</summary>
    InvalidAnchor
}

/// <summary>
/// Outcome record for a single executed mutant.
/// </summary>
/// <param name="Spec">The mutant specification that was evaluated.</param>
/// <param name="Outcome">Classification of how the build and test suite responded.</param>
/// <param name="DurationMs">Elapsed wall-clock time in milliseconds.</param>
/// <param name="Detail">Short diagnostic message explaining the result.</param>
public sealed record MutantResult(MutantSpec Spec, MutantOutcome Outcome, long DurationMs, string Detail);

/// <summary>
/// Deterministic, zero-Python C# mutation-testing engine for NexRT C++20/23/26 firmware
/// modules and SystemVerilog AXI4-Lite RTL.
/// </summary>
public static class Program
{
    /// <summary>
    /// Curated catalog of high-signal safety, security, and protocol mutants covering
    /// services, lifecycle, the journaling filesystem, ELF32 loader, script VM, monitor,
    /// core kernel/mutex/DMA, Cameo.Embed static VM, AXI4-Lite flash RTL, and hardware scheduler RTL.
    /// </summary>
    public static readonly MutantSpec[] Catalog =
    [
        // --- Filesystem & ECC (include/rtos_storage.hpp, src/storage.cpp) ---
        new("CLIC_ID", "services2", "include/rtos_clic.hpp",
            "raw & 0x80000fffu", "raw & 0x8000001fu",
            "clic_dispatch_test", "^clic_dispatch$", "Truncate source IDs to five bits"),
        new("CLIC_SHV", "services2", "include/rtos_clic.hpp",
            "r[2] | 0xc1u", "r[2] | 0xc0u",
            "services_test", "^services$", "Fail to request hardware vectoring"),
        new("POLL_MASK", "services2", "src/sync.cpp",
            "!(source.mask & bits)", "bits == 0",
            "services_test", "^services$", "Accept unrelated event flags"),
        new("SLAB_TRANSFER", "services2", "include/rtos_pool_queue.hpp",
            "slots_[h.slot].phase = Phase::queued;", "slots_[h.slot].phase = Phase::producer;",
            "services_test", "^services$", "Retain access after transfer"),
        new("SLAB_OWNER", "services2", "include/rtos_pool_queue.hpp",
            "h.owner != this || ", "",
            "services_test", "^services$", "Drop pool identity guard"),
        new("PREEMPT_DEPTH", "services2", "src/kernel.cpp",
            "local().current->preempt_depth &&", "false &&",
            "lifecycle_test", "^lifecycle$", "Preempt thread inside nested lock"),
        new("POOL_GENERATION", "lifecycle", "include/rtos_thread_pool.hpp",
            "h.generation == slots_[h.slot].generation", "true",
            "lifecycle_test", "^lifecycle$", "Accept a superseded handle"),
        new("POOL_OWNER", "lifecycle", "include/rtos_thread_pool.hpp",
            "h.owner == this", "true",
            "lifecycle_test", "^lifecycle$", "Ignore pool identity"),
        new("POOL_ACTIVE", "lifecycle", "include/rtos_thread_pool.hpp",
            "&t != detail::calling_thread() &&", "",
            "lifecycle_test", "^lifecycle$", "Allow reclamation during exit"),
        new("INIT_ORDER", "lifecycle", "include/rtos_init.hpp",
            "steps[i-1].order >= steps[i].order", "steps[i-1].order > steps[i].order",
            "lifecycle_test", "^lifecycle$", "Allow duplicate initialization orders"),
        new("STREAM_TRIGGER", "lifecycle", "include/rtos_stream.hpp",
            "while (used_ >= Trigger)", "while (used_ > 0)",
            "rtos_gaps_test", "^rtos_gaps$", "Wake below configured threshold"),
        new("STORAGE_HDR_CRC", "storage", "include/rtos_storage.hpp",
            "h.header_crc32 == compute_header_crc(h);",
            "true;",
            "storage_test", "^storage$",
            "Bypass JournalFs RecordHeader CRC-32C validation"),
        new("STORAGE_READ_PAYLOAD_CRC", "storage", "include/rtos_storage.hpp",
            "crc32c(page_buf_ + sizeof(RecordHeader), hdr.payload_bytes) != hdr.payload_crc32)",
            "false)",
            "storage_test", "^storage$",
            "Bypass JournalFs payload CRC-32C verification on read"),
        new("STORAGE_MOUNT_PAYLOAD_CRC", "storage", "include/rtos_storage.hpp",
            "crc32c(page_buf_ + sizeof(RecordHeader), hdr.payload_bytes) == hdr.payload_crc32);",
            "true);",
            "storage_fuzz_test", "^storage_fuzz$",
            "Accept corrupted/torn payload CRC during mount recovery"),
        new("STORAGE_MAX_FILE_SIZE", "storage", "include/rtos_storage.hpp",
            "if (length > max_file_bytes()) return FsResult::too_large;",
            "if (length >= max_file_bytes()) return FsResult::too_large;",
            "storage_test", "^storage$",
            "Off-by-one max_file_bytes() boundary check (> mutated to >=)"),
        new("STORAGE_ECC_RETIRE", "storage", "include/rtos_storage.hpp",
            "if (blocks_[victim].ecc_events >= ecc_retire_threshold_) {",
            "if (false) {",
            "nand_lifecycle_sim_test", "^nand_lifecycle_sim$",
            "Disable recurring-ECC block retirement"),
        new("STORAGE_TOMBSTONE_GC", "storage", "include/rtos_storage.hpp",
            "if (blocks_[b].min_seq != 0u && blocks_[b].min_seq < slot.delete_origin_seq) return true;",
            "return false;",
            "storage_fuzz_test", "^storage_fuzz$",
            "Re-inject GC tombstone zombie-file resurrection bug caught by storage_fuzz"),
        new("STORAGE_HAMMING_SYNDROME", "storage", "src/storage.cpp",
            "if ((d_even ^ d_odd) == 0x7FFu) {",
            "if ((d_even ^ d_odd) == 0x3FFu) {",
            "storage_test", "^storage$",
            "Corrupt 22-bit Hamming-256 1-bit syndrome mask"),
        new("STORAGE_HAMMING_CORR_BIT", "storage", "src/storage.cpp",
            "data[byte_idx] ^= static_cast<uint8_t>(1u << bit);",
            "data[byte_idx] ^= static_cast<uint8_t>(2u << bit);",
            "storage_test", "^storage$",
            "Flip wrong bit during Hamming-256 1-bit correction"),
        new("STORAGE_UNCORR_2BIT", "storage", "src/storage.cpp",
            "if (es == EccStatus::uncorrectable_2bit) return IoStatus::ecc_uncorrectable;",
            "if (false) return IoStatus::ecc_uncorrectable;",
            "storage_test", "^storage$",
            "Silently ignore uncorrectable 2-bit NAND read errors"),

        // --- Scheduler and service invariants ---
        new("CEILING_DROP", "services", "src/mutex.cpp",
            "if (m->ceiling_ > effective)", "if (false)",
            "safe_concurrency_test", "^safe_concurrency$", "Lose ceiling on recomputation"),
        new("TIMER_DRIFT", "services", "include/rtos_timers.hpp",
            "s.deadline += (late / s.period + 1u) * s.period;", "s.deadline = now + s.period;",
            "rtos_gaps_test", "^rtos_gaps$", "Re-anchor late periodic timer"),
        new("WATCHDOG_STALE", "services", "include/rtos_watchdog.hpp",
            "elapsed < 0x80000000u && elapsed >", "elapsed >",
            "rtos_gaps_test", "^rtos_gaps$", "Allow stale sample to trip watchdog"),
        new("EPOCH_TRUNCATE", "services", "include/rtos_clock.hpp",
            "ticks / hz_ * 1000000000ull + ticks % hz_ * 1000000000ull / hz_",
            "ticks * (1000000000ull / hz_)", "tier1_flight_test", "^tier1_flight$",
            "Truncate fractional nanoseconds per tick"),
        // --- ELF32 Loader (src/elf_loader.cpp) ---
        new("ELF_ICACHE_GUARD", "elf", "src/elf_loader.cpp",
            "if (!config.sync_icache) {",
            "if (false) {",
            "elf_loader_amp_test", "^elf_loader_amp$",
            "Disable NXR-147 mandatory sync_icache fail-closed guard"),
        new("ELF_ABI_VERSION", "elf", "src/elf_loader.cpp",
            "if (config.exports[i].abi_version != config.required_abi_version) {",
            "if (false) {",
            "elf_loader_amp_test", "^elf_loader_amp$",
            "Disable host export ABI version mismatch check"),
        new("ELF_ARM_MOVW_ADDEND", "elf", "src/elf_loader.cpp",
            "A = static_cast<int64_t>(static_cast<int16_t>(orig_imm16));",
            "A = static_cast<int64_t>(orig_imm16 & 0u);",
            "elf_loader_amp_test", "^elf_loader_amp$",
            "Re-inject Bug #5: ignore ARM SHT_REL MOVW/MOVT in-place addend"),
        new("ELF_RV32_HI20_ALIGN", "elf", "src/elf_loader.cpp",
            "        case r_riscv_hi20: {\n            if ((offset & 3u) != 0u) return LoadStatus::reloc_out_of_range;",
            "        case r_riscv_hi20: {\n            if (false) return LoadStatus::reloc_out_of_range;",
            "elf_loader_amp_test", "^elf_loader_amp$",
            "Allow unaligned RV32 HI20 instruction relocation"),
        new("ELF_ARM_MOVW_ALIGN", "elf", "src/elf_loader.cpp",
            "        case r_arm_movt_abs: {\n            if ((offset & 1u) != 0u) return LoadStatus::reloc_out_of_range;",
            "        case r_arm_movt_abs: {\n            if (false) return LoadStatus::reloc_out_of_range;",
            "elf_loader_amp_test", "^elf_loader_amp$",
            "Allow odd-byte unaligned Thumb-2 MOVW/MOVT relocation"),

        // --- Sandboxed Script VM (src/script_vm.cpp) ---
        new("SCRIPT_CRC_BYPASS", "script", "src/script_vm.cpp",
            "if (~crc != hdr.crc32c) {",
            "if (false) {",
            "script_vm_test", "^script_vm_e2e$",
            "Bypass Script VM CRC-32C tamper check"),
        new("SCRIPT_FUEL_BYPASS", "script", "src/script_vm.cpp",
            "if (fuel == 0) {",
            "if (false) {",
            "script_vm_test", "^script_vm_e2e$",
            "Disable fuel exhaustion termination bound"),
        new("SCRIPT_POKE_CAP", "script", "src/script_vm.cpp",
            "if (sid == sys_poke && !policy.allow_poke) {",
            "if (false) {",
            "script_vm_test", "^script_vm_e2e$",
            "Bypass sys_poke MMIO write capability policy"),
        new("SCRIPT_STORE_OOB", "script", "src/script_vm.cpp",
            "            case op_store: {\n                const uint32_t idx = regs_[ra] + static_cast<uint32_t>(simm);\n                if (idx >= scratch_words) {",
            "            case op_store: {\n                const uint32_t idx = regs_[ra] + static_cast<uint32_t>(simm);\n                if (idx > scratch_words) {",
            "script_vm_test", "^script_vm_e2e$",
            "Off-by-one scratchpad store bounds check"),

        // --- Diagnostic Monitor (src/monitor.cpp) ---
        new("MON_JOBID_UPPER", "monitor", "src/monitor.cpp",
            "if ((job_id >> 24) != 0u) return false;",
            "if (false) return false;",
            "tier2_monitor_test", "^tier2_monitor$",
            "Re-inject Bug #7: ignore corrupted upper 8 bits of job_id"),
        new("MON_EXCESS_TOKENS", "monitor", "src/monitor.cpp",
            "    if (pos < len) {\n        emit_line(\"ERR too many arguments\");\n        return false;\n    }",
            "    if (false) {\n        emit_line(\"ERR too many arguments\");\n        return false;\n    }",
            "tier2_monitor_test", "^tier2_monitor$",
            "Re-inject Bug #7: silently drop tokens past max_tokens"),
        new("MON_STALE_GEN", "monitor", "src/monitor.cpp",
            "if (job.generation != gen) return false;",
            "if (false) return false;",
            "tier2_monitor_test", "^tier2_monitor$",
            "Allow canceling a job with a stale generation tag"),

        // --- Synthesizable AXI4-Lite Flash RTL (rtl/*.sv) ---
        new("RTL_SPI_SLVERR_WR", "rtl", "rtl/nexrt_spi_flash_axi.sv",
            "            if (reg_wr && !reg_err) begin\n                unique case (reg_addr)",
            "            if (reg_wr) begin\n                case ({4'd0, reg_addr[7:0]})",
            "flash_axi_verilator_sim", "^flash_axi_verilator$",
            "Re-inject Bug #1: allow SLVERR aliased writes to mutate SPI registers"),
        new("RTL_SPI_CPHA1_HOLD", "rtl", "rtl/nexrt_spi_flash_axi.sv",
            "                        end else if (bit_idx != 4'd0) begin",
            "                        end else if (1'b0) begin",
            "flash_axi_verilator_sim", "^flash_axi_verilator$",
            "Re-inject Bug #3: break SPI Mode 1 / Mode 3 CPHA=1 MOSI shifting"),
        new("RTL_AXI_W_DEADLOCK", "rtl", "rtl/nexrt_flash_subsys_axi.sv",
            "    assign s_axi_wready  = rst_n && !have_w;",
            "    assign s_axi_wready  = rst_n && !have_w && s_axi_awvalid;",
            "flash_axi_verilator_sim", "^flash_axi_verilator$",
            "Re-inject Bug #2: couple AXI4-Lite WREADY combinationally to AWVALID"),
        new("RTL_ONFI_ECC_TAP", "rtl", "rtl/nexrt_onfi_nand_axi.sv",
            "        bit_odd[0]  = b[1] ^ b[3] ^ b[5] ^ b[7];",
            "        bit_odd[0]  = b[1] ^ b[3] ^ b[5];",
            "flash_axi_verilator_sim", "^flash_axi_verilator$",
            "Corrupt hardware 22-bit Hamming-256 ECC parity tap"),

        // --- Core Kernel, Mutex & DMA (src/scheduler.hpp, src/mutex.cpp, src/dma.cpp) ---
        new("KERN_SCHED_PRIO", "kernel", "src/scheduler.hpp",
            "if (available(*t, cpu) && (!best || priority(*t) > priority(*best))) {",
            "if (available(*t, cpu) && (!best || priority(*t) >= priority(*best))) {",
            "scheduler_test", "^scheduler$",
            "Break equal-priority FIFO tie-breaking in Scheduler::pick()"),
        new("KERN_MUTEX_DEADLOCK", "kernel", "src/mutex.cpp",
            "if (owner_ == self) return Result::deadlock;",
            "if (false) return Result::deadlock;",
            "mutex_test", "^mutex_inheritance$",
            "Disable recursive self-lock deadlock rejection in Mutex::lock()"),
        new("KERN_MUTEX_PI", "kernel", "src/mutex.cpp",
            "if (waiter->effective_priority > effective) effective = waiter->effective_priority;",
            "if (false) effective = waiter->effective_priority;",
            "mutex_test", "^mutex_inheritance$",
            "Disable priority inheritance propagation in Mutex::priority_changed()"),
        new("KERN_DMA_STALE_GEN", "kernel", "src/dma.cpp",
            "if (completion.ticket.generation != generation_) return Status::stale;",
            "if (false) return Status::stale;",
            "dma_test", "^dma_ownership$",
            "Accept stale DMA completion generation tickets in Channel::poll()"),

        // --- Cameo.Embed Static VM (include/cameo_embed_vm.hpp) ---
        new("CAMEO_CRC_BYPASS", "cameo", "include/cameo_embed_vm.hpp",
            "if (actual_crc != expected_crc) return Status::ChecksumMismatch;",
            "if (false && actual_crc != expected_crc) return Status::ChecksumMismatch;",
            "cameo_embed_test", "^cameo_embed$",
            "Bypass CEMB v1 Castagnoli CRC-32C verification in StaticVm::load()"),
        new("CAMEO_RO_WRITE_DENY", "cameo", "include/cameo_embed_vm.hpp",
            "if (axi_read_only_ && (flags & ImageFlags::kHasMemWrite) != 0u) {",
            "if (false) {",
            "cameo_embed_test", "^cameo_embed$",
            "Allow kHasMemWrite CEMB images under axi_read_only lockout"),
        new("CAMEO_ASHR_SIGN", "cameo", "include/cameo_embed_vm.hpp",
            "const uint64_t mask = (~uint64_t{0}) << (64u - static_cast<unsigned>(n));",
            "const uint64_t mask = 0u;",
            "cameo_embed_test", "^cameo_embed$",
            "Corrupt arithmetic right shift sign-extension in Op::AShr"),
        new("CAMEO_WATERMARK_STR", "cameo", "include/cameo_embed_vm.hpp",
            "if (mark.dyn_strs_used < dyn_strs_used_) dyn_strs_used_ = mark.dyn_strs_used;",
            "if (false) dyn_strs_used_ = mark.dyn_strs_used;",
            "cameo_embed_test", "^cameo_embed$",
            "Leak dynamic string descriptors across PoolWatermark reset"),

        // --- Hardware Scheduler RTL & AXI4-Lite Wrapper (rtl/nexrt_hw_sched*.sv) ---
        new("RTL_HWSCHED_AXI_RW", "hw_sched_rtl", "rtl/nexrt_hw_sched_axi.sv",
            "assign s_axi_arready = rst_n && !s_axi_rvalid && !do_write;",
            "assign s_axi_arready = rst_n && !s_axi_rvalid;",
            "hw_sched_axi_verilator_sim", "^hw_sched_axi_verilator$",
            "Re-inject simultaneous AXI4-Lite read/write core_addr collision"),
        new("RTL_HWSCHED_TMR_VOTE", "hw_sched_rtl", "rtl/nexrt_hw_sched.sv",
            "thr_v[i]        = vote19(thr_a[i], thr_b[i], thr_c[i]);",
            "thr_v[i]        = thr_a[i];",
            "hw_sched_verilator_sim", "^hw_sched_verilator$",
            "Disable 2-of-3 TMR majority voting on thread state registers")
    ];

    /// <summary>
    /// Applies a single mutant replacement to <paramref name="sourceText"/> if and only if
    /// <see cref="MutantSpec.Target"/> occurs exactly once.
    /// </summary>
    /// <param name="sourceText">Original file contents.</param>
    /// <param name="spec">Mutant specification to apply.</param>
    /// <param name="mutatedText">Receives the mutated file text on success.</param>
    /// <returns><c>true</c> if the target anchor matched uniquely; otherwise <c>false</c>.</returns>
    public static bool TryApplyMutant(string sourceText, MutantSpec spec, out string mutatedText)
    {
        // Anchors are authored with LF. Retain checkout line endings in mutants.
        if (sourceText.Contains("\r\n", StringComparison.Ordinal))
            spec = spec with { Target = spec.Target.ReplaceLineEndings("\r\n"),
                               Replacement = spec.Replacement.ReplaceLineEndings("\r\n") };
        int first = sourceText.IndexOf(spec.Target, StringComparison.Ordinal);
        if (first < 0)
        {
            mutatedText = string.Empty;
            return false;
        }
        int second = sourceText.IndexOf(spec.Target, first + spec.Target.Length, StringComparison.Ordinal);
        if (second >= 0)
        {
            mutatedText = string.Empty;
            return false;
        }
        mutatedText = string.Concat(
            sourceText.AsSpan(0, first),
            spec.Replacement,
            sourceText.AsSpan(first + spec.Target.Length));
        return true;
    }

    /// <summary>
    /// Entry point for <c>NexRT.Mutate</c>.
    /// Supports <c>self-test</c>, <c>check &lt;repo-root&gt;</c>, and
    /// <c>run &lt;repo-root&gt; &lt;build-dir&gt; [--suite &lt;name&gt;] [--timeout-sec &lt;N&gt;]</c>.
    /// </summary>
    /// <param name="args">Command-line arguments.</param>
    /// <returns>Zero on success (or 100% mutant kill score); non-zero on failure or surviving mutants.</returns>
    public static int Main(string[] args)
    {
        if (args.Length == 0)
        {
            PrintUsage();
            return 2;
        }

        return args[0] switch
        {
            "self-test" => RunSelfTest(),
            "check" when args.Length >= 2 => VerifyAnchors(args[1]),
            "run" when args.Length >= 3 => RunCampaign(args),
            _ => UsageError()
        };
    }

    private static int UsageError()
    {
        PrintUsage();
        return 2;
    }

    private static void PrintUsage()
    {
        Console.Error.WriteLine("Usage:");
        Console.Error.WriteLine("  NexRT.Mutate self-test");
        Console.Error.WriteLine("  NexRT.Mutate check <repo-root>");
        Console.Error.WriteLine("  NexRT.Mutate run <repo-root> <build-dir> [--suite all|services2|lifecycle|storage|services|elf|script|monitor|rtl|kernel|cameo|hw_sched_rtl] [--timeout-sec 20]");
    }

    private static int RunSelfTest()
    {
        var sample = "if (a < b) return 1;\nif (c == d) return 2;\n";
        var okSpec = new MutantSpec("T1", "test", "x.cpp", "a < b", "a <= b", "t", "^t$", "test");
        if (!TryApplyMutant(sample, okSpec, out var mutated) || !mutated.Contains("a <= b", StringComparison.Ordinal))
        {
            Console.Error.WriteLine("SELF-TEST FAIL: unique anchor replacement failed");
            return 1;
        }

        var missingSpec = okSpec with { Target = "nonexistent" };
        if (TryApplyMutant(sample, missingSpec, out _))
        {
            Console.Error.WriteLine("SELF-TEST FAIL: missing anchor should fail");
            return 1;
        }

        var dupSample = "x = 1;\nx = 1;\n";
        var dupSpec = okSpec with { Target = "x = 1;" };
        if (TryApplyMutant(dupSample, dupSpec, out _))
        {
            Console.Error.WriteLine("SELF-TEST FAIL: ambiguous duplicate anchor should fail");
            return 1;
        }

        var ids = new HashSet<string>(StringComparer.Ordinal);
        foreach (var m in Catalog)
        {
            if (!ids.Add(m.Id))
            {
                Console.Error.WriteLine($"SELF-TEST FAIL: duplicate mutant id {m.Id}");
                return 1;
            }
        }

        Console.WriteLine($"NexRT.Mutate self-test passed ({Catalog.Length} curated mutants registered).");
        return 0;
    }

    private static int VerifyAnchors(string repoRoot)
    {
        int failures = 0;
        foreach (var m in Catalog)
        {
            var path = Path.Combine(repoRoot, m.RelativeFile);
            if (!File.Exists(path))
            {
                Console.Error.WriteLine($"ANCHOR FAIL [{m.Id}]: missing file {m.RelativeFile}");
                failures++;
                continue;
            }
            var content = File.ReadAllText(path);
            if (!TryApplyMutant(content, m, out _))
            {
                Console.Error.WriteLine($"ANCHOR FAIL [{m.Id}]: target not found uniquely in {m.RelativeFile}");
                failures++;
            }
        }

        if (failures > 0)
        {
            Console.Error.WriteLine($"Anchor verification failed: {failures}/{Catalog.Length} invalid.");
            return 1;
        }

        Console.WriteLine($"NexRT.Mutate anchor verification passed ({Catalog.Length}/{Catalog.Length} unique targets).");
        return 0;
    }

    private static int RunCampaign(string[] args)
    {
        string repoRoot = Path.GetFullPath(args[1]);
        string buildDir = Path.GetFullPath(args[2]);
        string suite = "all";
        int timeoutSec = 20;

        for (int i = 3; i < args.Length; i++)
        {
            if (args[i] == "--suite" && i + 1 < args.Length)
            {
                suite = args[++i];
            }
            else if (args[i] == "--timeout-sec" && i + 1 < args.Length && int.TryParse(args[++i], out var t) && t > 0)
            {
                timeoutSec = t;
            }
        }

        var selected = Catalog
            .Where(m => suite.Equals("all", StringComparison.OrdinalIgnoreCase) ||
                        m.Suite.Equals(suite, StringComparison.OrdinalIgnoreCase))
            .ToArray();
        if (selected.Length == 0)
        {
            Console.Error.WriteLine($"No mutants match suite '{suite}'.");
            return 2;
        }

        var results = new List<MutantResult>(selected.Length);
        var touchedTargets = new HashSet<string>(StringComparer.Ordinal);

        Console.WriteLine($"=== NexRT.Mutate campaign: suite={suite}, mutants={selected.Length}, timeout={timeoutSec}s ===");
        foreach (var m in selected)
        {
            var res = EvaluateMutant(repoRoot, buildDir, m, timeoutSec);
            results.Add(res);
            touchedTargets.Add(m.BuildTarget);
            Console.WriteLine($"  [{res.Outcome,-15}] {m.Id,-26} ({res.DurationMs,5} ms) - {m.Description}");
        }

        // Rebuild touched targets cleanly against restored sources so buildDir stays fresh
        foreach (var target in touchedTargets)
        {
            _ = RunProcess("cmake", ["--build", buildDir, "--target", target], repoRoot, 120);
        }

        int killed = results.Count(r => r.Outcome is MutantOutcome.Killed or MutantOutcome.KilledByTimeout);
        int survived = results.Count(r => r.Outcome == MutantOutcome.Survived);
        int errors = results.Count(r => r.Outcome is MutantOutcome.BuildError or MutantOutcome.InvalidAnchor);
        double score = selected.Length > 0 ? (100.0 * killed / selected.Length) : 0.0;

        Console.WriteLine();
        Console.WriteLine($"Mutation Summary: {killed}/{selected.Length} killed ({score:F1}%), {survived} survived, {errors} build/anchor errors.");

        if (survived > 0 || errors > 0)
        {
            foreach (var r in results.Where(r => r.Outcome is MutantOutcome.Survived or MutantOutcome.BuildError or MutantOutcome.InvalidAnchor))
            {
                Console.Error.WriteLine($"  UNRESOLVED [{r.Outcome}] {r.Spec.Id}: {r.Detail}");
            }
            return 1;
        }
        return 0;
    }

    private static MutantResult EvaluateMutant(string repoRoot, string buildDir, MutantSpec spec, int timeoutSec)
    {
        var sw = Stopwatch.StartNew();
        var fullPath = Path.Combine(repoRoot, spec.RelativeFile);
        if (!File.Exists(fullPath))
        {
            return new MutantResult(spec, MutantOutcome.InvalidAnchor, sw.ElapsedMilliseconds, $"Missing {spec.RelativeFile}");
        }

        string original = File.ReadAllText(fullPath);
        if (!TryApplyMutant(original, spec, out string mutated))
        {
            return new MutantResult(spec, MutantOutcome.InvalidAnchor, sw.ElapsedMilliseconds, "Anchor missing or ambiguous");
        }

        try
        {
            File.WriteAllText(fullPath, mutated);
            var (buildCode, buildTimedOut, buildOut) = RunProcess(
                "cmake", ["--build", buildDir, "--target", spec.BuildTarget], repoRoot, 120);
            if (buildTimedOut || buildCode != 0)
            {
                return new MutantResult(spec, MutantOutcome.BuildError, sw.ElapsedMilliseconds,
                    $"Build failed (code={buildCode}): {FirstLine(buildOut)}");
            }

            var (testCode, testTimedOut, _) = RunProcess(
                "ctest", ["--test-dir", buildDir, "-R", spec.CtestRegex, "--output-on-failure"], repoRoot, timeoutSec);
            if (testTimedOut)
            {
                return new MutantResult(spec, MutantOutcome.KilledByTimeout, sw.ElapsedMilliseconds,
                    $"Killed by {timeoutSec}s timeout");
            }
            if (testCode != 0)
            {
                return new MutantResult(spec, MutantOutcome.Killed, sw.ElapsedMilliseconds,
                    $"Killed (ctest exit {testCode})");
            }
            return new MutantResult(spec, MutantOutcome.Survived, sw.ElapsedMilliseconds,
                "All selected tests passed with mutant active!");
        }
        finally
        {
            File.WriteAllText(fullPath, original);
        }
    }

    private static (int ExitCode, bool TimedOut, string Output) RunProcess(
        string fileName, string[] args, string workingDir, int timeoutSec)
    {
        var psi = new ProcessStartInfo
        {
            FileName = fileName,
            WorkingDirectory = workingDir,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false
        };
        foreach (var a in args) psi.ArgumentList.Add(a);

        using var proc = Process.Start(psi);
        if (proc is null) return (-1, false, "Failed to launch process");

        var stdoutTask = proc.StandardOutput.ReadToEndAsync();
        var stderrTask = proc.StandardError.ReadToEndAsync();
        bool exited = proc.WaitForExit(timeoutSec * 1000);
        if (!exited)
        {
            try { proc.Kill(entireProcessTree: true); } catch { /* best-effort cleanup */ }
            return (-1, true, "Timed out");
        }

        string combined = stdoutTask.GetAwaiter().GetResult() + "\n" + stderrTask.GetAwaiter().GetResult();
        return (proc.ExitCode, false, combined);
    }

    private static string FirstLine(string text)
    {
        foreach (var line in text.Split('\n'))
        {
            var trimmed = line.Trim();
            if (trimmed.Length > 0) return trimmed;
        }
        return "(no output)";
    }
}
