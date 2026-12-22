using System.Globalization;
using System.Text.Json;
using System.Text.Json.Serialization;
namespace NexRT.Configure;
/// <summary>A researched CPU/board profile; physical CPU capacity does not imply RTOS SMP support.</summary>
internal sealed record Target(string Id,string Architecture,string Cpu,string Status,int PhysicalCpuLimit,bool FirmwareReady,string[] Sources);
/// <summary>A bounded static feature set, shared by every target.</summary>
internal sealed record Profile(
    string Id,int MaxThreads,int TickHz,int IdleStackBytes,
    bool Metrics,bool StackGuard,bool RoundRobin,bool Ethernet,
    bool Web=false,bool Storage=false,bool Sync=false,bool Logging=false,
    bool FlightBuild=false,
    bool Boot=false,bool RmPeriod=false,bool Pool=false,bool Workqueue=false,
    bool ClockEpoch=false,bool Tickless=false,
    bool Topic=false,bool Trace=false,bool Monitor=false,
    bool Script=false,bool ElfLoader=false,bool Amp=false);
/// <summary>Explicit target and profile catalogue.</summary>
internal sealed record Catalogue(int SchemaVersion,Target[] Targets,Profile[] Profiles);
/// <summary>Generates deterministic CMake initial caches and checks configuration contracts.</summary>
internal static class Program
{
    /// <summary>Lists targets, generates a configuration, or executes configuration contract tests.</summary>
    public static int Main(string[] args)
    {
        try
        {
            if(args.Length<2) throw new ArgumentException("Usage: list ROOT | self-test ROOT | cmake-test ROOT | board-check ROOT JSON | generate ROOT TARGET PROFILE OUTPUT [CPU_COUNT] [up|amp|smp]");
            var path=Path.Combine(Path.GetFullPath(args[1]),"config/system.json");
            if(new FileInfo(path).Length>1024*1024) throw new InvalidDataException("Catalogue exceeds 1 MiB.");
            var catalogue=JsonSerializer.Deserialize(File.ReadAllText(path), ConfigurationJsonContext.Default.Catalogue) ?? throw new InvalidDataException("Null catalogue.");
            Validate(catalogue);
            switch(args[0])
            {
                case "list" when args.Length==2:
                    foreach(var target in catalogue.Targets) Console.WriteLine($"{target.Id,-25} {target.Cpu,-22} {target.Status}; firmware={(target.FirmwareReady?"cross-built, target-unverified":"planned")}");
                    Console.WriteLine("Profiles: "+string.Join(", ",catalogue.Profiles.Select(p=>p.Id))); break;
                case "self-test" when args.Length==2: SelfTest(catalogue); BoardContracts.SelfTest(); break;
                case "board-check" when args.Length==3: BoardContracts.Check(Path.GetFullPath(args[2])); break;
                case "cmake-test" when args.Length==2: ConfigurationChecks.Run(Path.GetFullPath(args[1])); break;
                case "generate" when args.Length is >=5 and <=7:
                    var selected=catalogue.Targets.SingleOrDefault(t=>t.Id==args[2]) ?? throw new ArgumentException("Unknown target.");
                    var profile=catalogue.Profiles.SingleOrDefault(p=>p.Id==args[3]) ?? throw new ArgumentException("Unknown profile.");
                    int cpus=args.Length>=6?int.Parse(args[5],CultureInfo.InvariantCulture):1;
                    string mode=args.Length>=7?args[6]:"up";
                    var content=Render(selected,profile,cpus,mode);
                    var output=Path.GetFullPath(args[4]); Directory.CreateDirectory(Path.GetDirectoryName(output)!);
                    File.WriteAllText(output+".tmp",content); File.Move(output+".tmp",output,true);
                    Console.WriteLine($"Generated {output}. Target status: {selected.Status}. Planned ports deliberately fail firmware configure."); break;
                default: throw new ArgumentException("Unknown command or argument count.");
            }
            return 0;
        }
        catch(Exception error){Console.Error.WriteLine(error.Message);return 1;}
    }
    /// <summary>Checks identifiers, sizes, unique identities, and allowed readiness states before generating CMake.</summary>
    private static void Validate(Catalogue c)
    {
        bool Id(string value)=>!string.IsNullOrEmpty(value)&&value.Length<=64&&value.All(ch=>char.IsAsciiLetterOrDigit(ch)||ch=='-');
        if(c.SchemaVersion!=1||c.Targets.Length is <1 or >64||c.Profiles.Length is <1 or >32) throw new InvalidDataException("Unsupported schema/count.");
        if(c.Targets.Select(t=>t.Id).Distinct().Count()!=c.Targets.Length||c.Profiles.Select(p=>p.Id).Distinct().Count()!=c.Profiles.Length) throw new InvalidDataException("Duplicate identity.");
        foreach(var t in c.Targets)
            if(!Id(t.Id)||t.PhysicalCpuLimit is <1 or >64||t.Status is not("planned" or "provisional" or "cross-built" or "simulation-bringup")||
               t.FirmwareReady!=((t.Id is "riscue" or "tang-nano-20k-z80" or "pico2-w-rp2350" or "esp32-s3-lx7" or "frdm-mcxn947" or "imxrt1180-cm33" or "imxrt1180-cm7" or "am243x-r5f" or "esp32-p4-rv32" or "hercules-rm57l"&&t.Status=="cross-built")||(t.Id is "qemu-mps2-m3" or "z80-sim"&&t.Status=="simulation-bringup")))
                throw new InvalidDataException("Invalid target/readiness.");
        foreach(var p in c.Profiles)
        {
            if(!Id(p.Id)||p.MaxThreads is <1 or >255||p.TickHz is <1 or >1000000||p.IdleStackBytes is <512 or >1048576||p.IdleStackBytes%16!=0||p.Logging&&!p.Sync)
                throw new InvalidDataException("Invalid profile capacity or logging dependency.");
        }
    }
    /// <summary>Renders static capacities and developer-selected optional modules.</summary>
    private static string Render(Target t,Profile p,int cpus,string mode)
    {
        if(cpus<1||cpus>t.PhysicalCpuLimit) throw new ArgumentException("CPU count exceeds selected hardware profile.");
        bool dualSmp=t.Id is "pico2-w-rp2350" or "esp32-s3-lx7" or "frdm-mcxn947" or "am243x-r5f" or "esp32-p4-rv32"&&cpus==2&&mode=="smp";
        if(!dualSmp&&(mode!="up"||cpus!=1)) throw new ArgumentException("Catalogue boards accept one CPU (dual-core SMP boards also accept 2/smp). Configure ports/multicore for QEMU AMP/SMP.");
        if(p.Logging&&!p.Sync) throw new ArgumentException("Logging requires synchronization.");
        string On(bool value)=>value?"ON":"OFF";
        return $"# Generated by NexRT.Configure. Edit config/system.json or select another profile.\n# Target status: {t.Status}; hardware execution is unverified.\n"+
            $"set(RTOS_TARGET_ID {t.Id} CACHE STRING \"Target\" FORCE)\nset(RTOS_BUILD_FIRMWARE ON CACHE BOOL \"Firmware\" FORCE)\n"+
            $"set(RTOS_CPU_COUNT {cpus} CACHE STRING \"CPUs\" FORCE)\nset(RTOS_MULTIPROCESSING {mode} CACHE STRING \"Mode\" FORCE)\n"+
            $"set(RTOS_MAX_THREADS {p.MaxThreads} CACHE STRING \"Thread capacity\" FORCE)\nset(RTOS_TICK_HZ {p.TickHz} CACHE STRING \"Tick rate\" FORCE)\nset(RTOS_IDLE_STACK_BYTES {p.IdleStackBytes} CACHE STRING \"Idle stack\" FORCE)\n"+
            $"set(RTOS_METRICS {On(p.Metrics)} CACHE BOOL \"Metrics\" FORCE)\nset(RTOS_STACK_GUARD {On(p.StackGuard)} CACHE BOOL \"Guards\" FORCE)\nset(RTOS_ROUND_ROBIN {On(p.RoundRobin)} CACHE BOOL \"Slicing\" FORCE)\nset(RTOS_ETHERNET {On(p.Ethernet)} CACHE BOOL \"Ethernet adapter\" FORCE)\n"+
            $"set(RTOS_WEB {On(p.Web)} CACHE BOOL \"HTTP component\" FORCE)\nset(RTOS_STORAGE {On(p.Storage)} CACHE BOOL \"Flash storage\" FORCE)\nset(RTOS_SYNC {On(p.Sync)} CACHE BOOL \"Synchronization\" FORCE)\nset(RTOS_LOGGING {On(p.Logging)} CACHE BOOL \"Queued logging\" FORCE)\n"+
            $"set(RTOS_FLIGHT_BUILD {On(p.FlightBuild)} CACHE BOOL \"Flight profile tag\" FORCE)\n"+
            $"set(RTOS_BOOT {On(p.Boot)} CACHE BOOL \"Boot handoff\" FORCE)\nset(RTOS_RM_PERIOD {On(p.RmPeriod)} CACHE BOOL \"Rate-monotonic period\" FORCE)\nset(RTOS_POOL {On(p.Pool)} CACHE BOOL \"Fixed block pool\" FORCE)\nset(RTOS_WORKQUEUE {On(p.Workqueue)} CACHE BOOL \"Workqueue\" FORCE)\n"+
            $"set(RTOS_CLOCK_EPOCH {On(p.ClockEpoch)} CACHE BOOL \"Epoch clock\" FORCE)\nset(RTOS_TICKLESS {On(p.Tickless)} CACHE BOOL \"Tickless idle\" FORCE)\nset(RTOS_TOPIC {On(p.Topic)} CACHE BOOL \"Static pub/sub\" FORCE)\nset(RTOS_TRACE {On(p.Trace)} CACHE BOOL \"Binary flight recorder\" FORCE)\n"+
            $"set(RTOS_MONITOR {On(p.Monitor)} CACHE BOOL \"Diagnostic monitor\" FORCE)\nset(RTOS_SCRIPT {On(p.Script)} CACHE BOOL \"Sandboxed bytecode VM\" FORCE)\nset(RTOS_ELF_LOADER {On(p.ElfLoader)} CACHE BOOL \"Optional ELF32 loader\" FORCE)\nset(RTOS_AMP {On(p.Amp)} CACHE BOOL \"AMP shared-memory channel\" FORCE)\n";
    }
    /// <summary>Exercises invalid topology, capacities and readiness, plus deterministic rendering of modular profiles.</summary>
    private static void SelfTest(Catalogue c)
    {
        void Reject(Action operation){try{operation();}catch(ArgumentException){return;}catch(InvalidDataException){return;}throw new InvalidOperationException("Invalid configuration accepted.");}
        var t=c.Targets.Single(t=>t.Id=="riscue"); var p=c.Profiles.Single(p=>p.Id=="minimal");
        var pico=c.Targets.Single(t=>t.Id=="pico2-w-rp2350");
        var esp=c.Targets.Single(t=>t.Id=="esp32-s3-lx7");
        Reject(()=>Render(t,p,2,"smp")); Reject(()=>Render(t,p,1,"amp")); Reject(()=>Render(t,p,0,"up")); Reject(()=>Render(t,p,1,"bogus"));
        Reject(()=>Render(pico,p,3,"smp")); Reject(()=>Render(pico,p,2,"up")); Reject(()=>Render(pico,p,2,"amp"));
        Reject(()=>Render(esp,p,3,"smp")); Reject(()=>Render(esp,p,2,"up")); Reject(()=>Render(esp,p,2,"amp"));
        var picoSmp=Render(pico,p,2,"smp");
        if(!picoSmp.Contains("set(RTOS_CPU_COUNT 2")||!picoSmp.Contains("set(RTOS_MULTIPROCESSING smp"))
            throw new InvalidOperationException("Pico 2 W SMP flags missing.");
        var picoUp=Render(pico,p,1,"up");
        if(!picoUp.Contains("set(RTOS_CPU_COUNT 1")||!picoUp.Contains("set(RTOS_MULTIPROCESSING up"))
            throw new InvalidOperationException("Pico 2 W UP flags missing.");
        var espSmp=Render(esp,p,2,"smp");
        if(!espSmp.Contains("set(RTOS_CPU_COUNT 2")||!espSmp.Contains("set(RTOS_MULTIPROCESSING smp"))
            throw new InvalidOperationException("ESP32-S3 SMP flags missing.");
        var espUp=Render(esp,p,1,"up");
        if(!espUp.Contains("set(RTOS_CPU_COUNT 1")||!espUp.Contains("set(RTOS_MULTIPROCESSING up"))
            throw new InvalidOperationException("ESP32-S3 UP flags missing.");
        foreach(var smpId in new[]{"frdm-mcxn947","am243x-r5f","esp32-p4-rv32"})
        {
            var board=c.Targets.Single(x=>x.Id==smpId);
            Reject(()=>Render(board,p,3,"smp")); Reject(()=>Render(board,p,2,"up"));
            var smpOut=Render(board,p,2,"smp");
            if(!smpOut.Contains("set(RTOS_CPU_COUNT 2")||!smpOut.Contains("set(RTOS_MULTIPROCESSING smp"))
                throw new InvalidOperationException(smpId+" SMP flags missing.");
        }
        foreach(var upId in new[]{"imxrt1180-cm33","imxrt1180-cm7","hercules-rm57l"})
        {
            var board=c.Targets.Single(x=>x.Id==upId);
            Reject(()=>Render(board,p,2,"smp"));
            var upOut=Render(board,p,1,"up");
            if(!upOut.Contains("set(RTOS_CPU_COUNT 1")||!upOut.Contains("set(RTOS_MULTIPROCESSING up"))
                throw new InvalidOperationException(upId+" UP flags missing.");
        }
        Reject(()=>Validate(c with{Profiles=[p with{MaxThreads=0}]}));
        Reject(()=>Validate(c with{Profiles=[p with{IdleStackBytes=513}]}));
        Reject(()=>Validate(c with{Targets=[t with{Id="bad\ncommand"}]}));
        Reject(()=>Validate(c with{Targets=[t with{Id="fake",FirmwareReady=true}]}));
        Reject(()=>Render(t,p with{Logging=true,Sync=false},1,"up"));
        Reject(()=>Validate(c with{Profiles=[p with{Logging=true,Sync=false}]}));
        var flightOptIn=Render(t,p with{FlightBuild=true,Monitor=true,Script=true,ElfLoader=true},1,"up");
        if(!flightOptIn.Contains("set(RTOS_FLIGHT_BUILD ON")||!flightOptIn.Contains("set(RTOS_MONITOR ON")||!flightOptIn.Contains("set(RTOS_SCRIPT ON")||!flightOptIn.Contains("set(RTOS_ELF_LOADER ON"))
            throw new InvalidOperationException("Developer opt-in flight flags missing.");
        var logging=Render(t,p with{Logging=true,Sync=true},1,"up");
        if(!logging.Contains("set(RTOS_LOGGING ON")||!logging.Contains("set(RTOS_SYNC ON")) throw new InvalidOperationException("Logging flags missing.");
        var first=Render(t,p,1,"up");
        if(first!=Render(t,p,1,"up")||!first.Contains("set(RTOS_ETHERNET OFF")||!first.Contains("set(RTOS_METRICS OFF")) throw new InvalidOperationException("Non-deterministic or incorrect minimal output.");
        foreach(var target in c.Targets) _=Render(target,p,1,"up");
        Console.WriteLine("PASS: topology, capacity, modular developer choice, injection, readiness, deterministic generation and all planned target configurations.");
    }
}
