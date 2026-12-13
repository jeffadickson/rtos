using System.Diagnostics;
using System.Globalization;
using System.Security.Cryptography;
using System.Xml.Linq;
using NexRT.Host;

namespace Rtos.Tools;

/// <summary>Runs both elapsed-time I/O profiles under one host admission budget.</summary>
internal static class IoSoak
{
    private static readonly string[] Cases = ["arm-amp", "arm-smp", "rv-amp", "rv-smp"];

    // Each QEMU needs two vCPUs. A single available CPU can still run one
    // machine. Preserve the original two independent -j2 loops on large hosts.
    private static int Guests(int processors) => Math.Clamp(processors / 2, 1, 4);

    // Hash exactly the files loaded by the four normal QEMU commands.
    private static string[] Images(string[] builds)
    {
        string[] files = ["arm-amp.bin", "arm-amp-peer.elf", "arm-smp.bin",
            "rv-amp.elf", "rv-amp-peer.elf", "rv-smp.elf"];
        return builds.SelectMany(root => files.Select(file =>
        {
            string path = Path.Combine(root, "ports", "multicore", file);
            using var input = File.OpenRead(path);
            return $"{Convert.ToHexString(SHA256.HashData(input))}  {path}";
        })).ToArray();
    }

    private static string Profile(string path, bool protect)
    {
        var root = Path.GetFullPath(path);
        if (!Directory.Exists(root)) throw new DirectoryNotFoundException(root);
        var cache = File.ReadAllLines(Path.Combine(root, "CMakeCache.txt"));
        foreach (var (key, value) in new[] {
            ("RTOS_TARGET_ID", "qemu-virt-dual"), ("RTOS_IO_STRESS", "ON"),
            ("RTOS_USER_MODE", protect ? "ON" : "OFF"), ("RTOS_MULTIPROCESSING", "both") })
        {
            var line = cache.SingleOrDefault(s => s.StartsWith(key + ":", StringComparison.Ordinal));
            if (line is null || !line.EndsWith("=" + value, StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException($"Expected {key}={value} in {root}");
        }
        return root;
    }

    // A zero process exit alone cannot establish a complete batch. CTest
    // can skip a disabled case or filter out every test without running QEMU.
    private static bool Complete(XElement suite)
    {
        var tests = suite.Elements("testcase").ToArray();
        return suite.Name == "testsuite" && tests.Length == Cases.Length &&
            Cases.All(name => tests.Any(t => (string?)t.Attribute("name") == name &&
                (string?)t.Attribute("status") == "run" &&
                !t.Elements().Any(e => e.Name.LocalName is "error" or "failure" or "skipped") &&
                t.Element("system-out")?.Value.Trim() == "NexRT PASS"));
    }

    /// <summary>Admit whole batches until a monotonic cutoff or fixed count. Drain every admitted test.</summary>
    internal static async Task<int> Run(Dictionary<string,string> options)
    {
        bool timed = options.ContainsKey("seconds");
        if (!int.TryParse(options.GetValueOrDefault("max-guests", "4"), NumberStyles.None,
                CultureInfo.InvariantCulture, out int cap) || cap is < 1 or > 4 ||
            options.Count != (options.ContainsKey("max-guests") ? 5 : 4) ||
            !options.TryGetValue("privileged", out var off) ||
            !options.TryGetValue("protected", out var on) || !options.TryGetValue("output", out var output) ||
            !int.TryParse(options.GetValueOrDefault(timed ? "seconds" : "batches"),
                NumberStyles.None, CultureInfo.InvariantCulture, out int limit) || limit < 1 ||
            options.Values.Any(string.IsNullOrWhiteSpace))
            throw new ArgumentException("io-soak --privileged OFF_BUILD --protected ON_BUILD --output EXISTING_DIR (--seconds N | --batches N) [--max-guests 1..4]");
        string[] builds = [Profile(off, false), Profile(on, true)];
        if (!Directory.Exists(output)) throw new DirectoryNotFoundException(output);
        var images = Images(builds);
        string run = Directory.CreateDirectory(Path.Combine(Path.GetFullPath(output), $"io-{Guid.NewGuid():N}")).FullName;
        File.WriteAllLines(Path.Combine(run, "images.sha256"), images);
        int processors = Environment.ProcessorCount;
        int guests = Math.Min(cap, Guests(processors));
        string header = $"UTC={DateTimeOffset.UtcNow:O} processors={processors} guests={guests} " +
            $"{(timed ? "seconds" : "batches")}={limit}";
        Console.WriteLine($"{header} output={run}");
        File.WriteAllLines(Path.Combine(run, "run.txt"), [header, ..builds]);
        int[] batches = [0, 0], failed = [0, 0];
        var clock = Stopwatch.StartNew();

        async Task Batch(int profile, int jobs)
        {
            int n = ++batches[profile];
            string tag = $"{(profile == 0 ? "OFF" : "ON")}-{n}";
            string path = Path.Combine(run, tag);
            var start = new ProcessStartInfo("ctest");
            foreach (var arg in new[] { "--test-dir", builds[profile], "-j" + jobs, "-R",
                "^(arm|rv)-(amp|smp)$", "--no-tests=error", "--output-on-failure", "--output-junit", path + ".xml" })
                start.ArgumentList.Add(arg);
            long begin = clock.ElapsedMilliseconds;
            // Outer guard covers four serial ten-second cases plus startup
            // and pipe drain. The per-case CTest deadlines remain authoritative.
            var result = await HostProcess.Run(start, TimeSpan.FromSeconds(60));
            string status = $"start_ms={begin} end_ms={clock.ElapsedMilliseconds} jobs={jobs} " +
                $"exit={result.ExitCode} timeout={result.TimedOut} truncated={result.OutputLimit} io={result.IoError}";
            await File.WriteAllTextAsync(path + ".log", status + Environment.NewLine + result.Output);
            if (result.TimedOut || result.OutputLimit || result.IoError != null)
                throw new IOException($"{tag} runner failure {status}");
            if (result.ExitCode != 0 || !Complete(XElement.Load(path + ".xml")))
            {
                ++failed[profile];
                string cause = result.ExitCode == 0 ? "Incomplete or invalid four-case report" : "CTest failure";
                Console.Error.WriteLine($"{cause} in {tag} {status}");
            }
        }

        // If a runner or filesystem error prevents evidence collection, stop
        // admitting new batches in the other loop and drain its current one.
        using var stop = new CancellationTokenSource();
        bool Admit(int profile) => !stop.IsCancellationRequested &&
            (timed ? clock.Elapsed.TotalSeconds < limit : batches[profile] < limit);
        async Task Loop(int profile, int jobs)
        {
            try { while (Admit(profile)) await Batch(profile, jobs); }
            catch { stop.Cancel(); throw; }
        }
        if (guests == 1)
        {
            // Alternate profiles so one cannot occupy the entire window.
            for (int i = 0; Admit(i); i ^= 1) await Batch(i, 1);
        }
        else await Task.WhenAll(Loop(0, guests / 2), Loop(1, guests - guests / 2));

        bool stable = images.SequenceEqual(Images(builds));
        string summary = $"batches_OFF={batches[0]} batches_ON={batches[1]} failed_OFF={failed[0]} " +
            $"failed_ON={failed[1]} elapsed_ms={clock.ElapsedMilliseconds} images_stable={stable}";
        File.AppendAllText(Path.Combine(run, "run.txt"), summary + Environment.NewLine);
        Console.WriteLine(summary);
        if (batches.Min() == 0) Console.Error.WriteLine("Window ended before both profiles ran.");
        if (!stable) Console.Error.WriteLine("Firmware hashes changed during the campaign.");
        return stable && batches.Min() > 0 && failed.Sum() == 0 ? 0 : 1;
    }

    /// <summary>Exercise admission limits and reject incomplete or misleading reports.</summary>
    internal static void Check()
    {
        var random = new Random(0x5150);
        foreach (int cpus in Enumerable.Range(1, 12).Concat(Enumerable.Range(0, 1000).Select(_ => random.Next(1, 4097))))
        {
            int n = Guests(cpus);
            if (n is < 1 or > 4 || (n > 1 && 2*n > cpus) || (n < 4 && 2*(n+1) <= cpus))
                throw new InvalidOperationException("Invalid guest budget.");
        }
        var suite = new XElement("testsuite", Cases.Select(name => new XElement("testcase",
            new XAttribute("name", name), new XAttribute("status", "run"), new XElement("system-out", "NexRT PASS\n"))));
        if (!Complete(suite)) throw new InvalidOperationException("Complete batch rejected.");
        foreach (var change in new Action<XElement>[] {
            t => t.Remove(), t => t.Add(new XElement("failure")), t => t.Add(new XElement("skipped")),
            t => t.SetAttributeValue("status", "notrun"), t => t.SetAttributeValue("name", "rv-smp"),
            t => t.SetElementValue("system-out", "NexRT PASS\nNexRT FAIL") })
        {
            var copy = new XElement(suite);
            change(copy.Elements().First());
            if (Complete(copy)) throw new InvalidOperationException("Incomplete batch accepted.");
        }
    }
}
