using System.Diagnostics;
using System.Security.Cryptography;
using NexRT.Host;

/// <summary>Runs bounded real-kernel Zilog Z80 simulations across varied timer arrival scales.</summary>
internal static class Program
{
    /// <summary>Entry point supporting --self-test and campaign execution against nexrt_z80_machine.</summary>
    /// <param name="args">Either --self-test, --fixture MODE, or MACHINE ELF OUTPUT_DIR [--mode stress|nano].</param>
    /// <returns>Zero on passing simulation evidence; one on failure.</returns>
    public static async Task<int> Main(string[] args)
    {
        try
        {
            if (args.Length == 2 && args[0] == "--fixture") return await Fixture(args[1]);
            if (args.Length == 1 && args[0] == "--self-test") { await SelfTest(); RomPacker.SelfTest(); return 0; }
            if (args.Length == 3 && args[0] == "--pack-rom")
            {
                string packElf = Path.GetFullPath(args[1]);
                if (!File.Exists(packElf))
                    throw new FileNotFoundException("Missing Z80 firmware ELF for ROM packing.", packElf);
                RomPacker.Pack(packElf, Path.GetFullPath(args[2]));
                return 0;
            }
            string mode = "stress";
            if (args.Length == 5 && args[3] == "--mode")
            {
                mode = args[4];
                if (mode is not ("stress" or "nano"))
                    throw new ArgumentException("Mode must be 'stress' or 'nano'.");
            }
            else if (args.Length != 3)
            {
                throw new ArgumentException("Usage: NexRT.Z80Sim Z80_MACHINE FIRMWARE_ELF OUTPUT_DIRECTORY [--mode stress|nano] | --pack-rom FIRMWARE_ELF OUTPUT_DIR");
            }

            string machine = Path.GetFullPath(args[0]);
            string elf = Path.GetFullPath(args[1]);
            if (!File.Exists(machine) || !File.Exists(elf))
                throw new FileNotFoundException("Missing Z80 simulator executable or firmware ELF.");

            string root = Path.Combine(Path.GetFullPath(args[2]), DateTime.UtcNow.ToString("yyyyMMdd-HHmmss-fff"));
            Directory.CreateDirectory(root);
            string elfHash = await Digest(elf);
            string machineHash = await Digest(machine);
            await File.WriteAllTextAsync(
                Path.Combine(root, "manifest.txt"),
                $"MACHINE={machine}\nMACHINE_SHA256={machineHash}\nELF={elf}\nELF_SHA256={elfHash}\nMODE={mode}\nTIMER_SCALES=1,2,3\n");

            foreach (int scale in new[] { 1, 2, 3 })
            {
                await Run(
                    machine,
                    ["--timer-scale", scale.ToString(), "--summary", elf],
                    Path.Combine(root, $"scale-{scale}.log"),
                    mode);
            }

            if (elfHash != await Digest(elf) || machineHash != await Digest(machine))
                throw new IOException("Firmware ELF or Z80 simulator changed during the campaign.");

            await File.WriteAllTextAsync(
                Path.Combine(root, "PASS.txt"),
                $"Three bounded single-hart Z80 {mode} simulation runs passed (timer scales 1, 2, 3).\n");
            Console.WriteLine($"Z80 {mode} evidence: {root}");
            return 0;
        }
        catch (Exception error)
        {
            Console.Error.WriteLine(error.Message);
            return 1;
        }
    }

    /// <summary>Computes the lowercase SHA-256 hex digest of a file.</summary>
    private static async Task<string> Digest(string path)
    {
        await using var stream = File.OpenRead(path);
        return Convert.ToHexStringLower(await SHA256.HashDataAsync(stream));
    }

    /// <summary>Provides finite subprocess fixtures used exclusively by --self-test.</summary>
    private static async Task<int> Fixture(string mode)
    {
        switch (mode)
        {
            case "exit": Console.WriteLine("FIXTURE_OK"); return 0;
            case "error": Console.Error.WriteLine("FIXTURE_ERROR"); return 7;
            case "sleep": await Task.Delay(5000); return 0;
            case "flood": for (;;) Console.Write(new string('x', 4096));
            default: throw new ArgumentException("Unknown process fixture.");
        }
    }

    /// <summary>Verifies child exit propagation, timeout enforcement, and output truncation limits.</summary>
    private static async Task SelfTest()
    {
        string executable = Environment.ProcessPath ?? throw new IOException("Missing native process path.");
        if (Path.GetFileNameWithoutExtension(executable).Equals("dotnet", StringComparison.OrdinalIgnoreCase))
            throw new NotSupportedException("Self-test requires the native runner executable.");

        async Task<HostResult> Probe(string mode, TimeSpan limit, int cap = 8192)
        {
            var start = new ProcessStartInfo(executable);
            start.ArgumentList.Add("--fixture");
            start.ArgumentList.Add(mode);
            return await HostProcess.Run(start, limit, cap);
        }

        var normal = await Probe("exit", TimeSpan.FromSeconds(10));
        if (normal.ExitCode != 0 || normal.TimedOut || !normal.Output.Contains("FIXTURE_OK", StringComparison.Ordinal))
            throw new IOException("Normal process fixture failed.");
        var failure = await Probe("error", TimeSpan.FromSeconds(10));
        if (failure.ExitCode != 7 || !failure.Output.Contains("FIXTURE_ERROR", StringComparison.Ordinal))
            throw new IOException("Exit propagation fixture failed.");
        var timeout = await Probe("sleep", TimeSpan.FromMilliseconds(500));
        if (!timeout.TimedOut)
            throw new IOException("Execution timeout fixture failed.");
        var flood = await Probe("flood", TimeSpan.FromSeconds(10), 512);
        if (!flood.OutputLimit || flood.Output.Length != 512)
            throw new IOException("Output-cap fixture failed.");
        Console.WriteLine("PASS: Z80 runner process exit, timeout, and output-cap self-tests.");
    }

    /// <summary>Executes one bounded Z80 simulation run and validates required coverage markers.</summary>
    private static async Task Run(string executable, string[] arguments, string log, string mode)
    {
        var start = new ProcessStartInfo(executable)
        {
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false
        };
        foreach (string argument in arguments) start.ArgumentList.Add(argument);
        var result = await HostProcess.Run(start, TimeSpan.FromSeconds(120));
        await File.WriteAllTextAsync(log, result.Output);
        if (result.TimedOut) throw new TimeoutException("Z80 simulation exceeded 120 seconds; see " + log);
        if (result.OutputLimit || result.IoError is not null) throw new IOException("Z80 output failure; see " + log);

        string[] lines = result.Output.Split('\n').Select(line => line.TrimEnd('\r')).ToArray();
        if (result.ExitCode != 0 || lines.Any(line => line.StartsWith("FAIL:", StringComparison.Ordinal)))
            throw new InvalidOperationException($"Z80 guest failed (exit {result.ExitCode}); see {log}");
        if (!lines.Any(line => line.StartsWith("SIM_SUMMARY: exit=0 ", StringComparison.Ordinal)))
            throw new IOException("Missing SIM_SUMMARY line; see " + log);

        string[] required = mode == "nano"
            ? ["Z80_NANO_PASS"]
            : [
                "PASS: external IRQ line 0",
                "PASS: register and shadow-register canaries",
                "PASS: masked timer catch-up and counter continuity",
                "PASS: finite timeouts, FIFO limits, priority inheritance",
                "Z80_STRESS_PASS"
            ];
        foreach (string marker in required)
        {
            if (!lines.Contains(marker))
                throw new IOException($"Missing Z80 coverage marker '{marker}'; see {log}");
        }
    }
}
