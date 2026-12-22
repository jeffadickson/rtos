using System.Buffers.Binary;
using System.Net;
using System.Text;

namespace Rtos.Tools;

/// <summary>Converts NexRT NXTR trace dumps to Eclipse ThreadX TraceX (.trx), validates .trx files, and emits ASCII/HTML thread timelines.</summary>
internal static class TraceXTool
{
    private const uint TraceXMagicLe = 0x54585442u; // "TXTB" read little-endian (bytes 42 54 58 54)
    private const uint TraceXMagicBe = 0x42545854u; // "TXTB" read big-endian (bytes 54 58 54 42)
    private const uint TraceXReserved2 = 0xAAAAAAAAu;
    private const uint TraceXReserved3 = 0xBBBBBBBBu;
    private const uint TraceXReserved4 = 0xCCCCCCCCu;
    private const uint TraceXIsrThreadPtr = 0xFFFFFFFFu;
    private const uint TraceXInitThreadPtr = 0xF0F0F0F0u;
    private const uint TraceXInvalidEvent = 0xFFFFFFFFu;
    private const uint NxtrMagic = 0x5254584Eu; // "NXTR"
    private const int HeaderBytes = 48;
    private const int EventBytes = 32;
    private const int DefaultNameBytes = 32;

    /// <summary>Parsed object registry entry from a TraceX (.trx) binary buffer.</summary>
    internal sealed record TraceObject(byte Type, uint Pointer, uint Priority, uint Param1, uint Param2, string Name);

    /// <summary>Parsed event entry from a TraceX (.trx) circular buffer in chronological order.</summary>
    internal sealed record TraceEvent(uint ThreadPtr, uint RawPriority, uint EventId, uint Timestamp, uint Info1, uint Info2, uint Info3, uint Info4);

    /// <summary>Parsed TraceX (.trx) document ready for ASCII or HTML rendering.</summary>
    internal sealed record TraceDocument(bool LittleEndian, uint TimerMask, uint BaseAddress, ushort NameSize, TraceObject[] Objects, TraceEvent[] Events);

    /// <summary>CLI handler for <c>tracex-convert</c>: converts an NXTR binary ring dump to a TraceX <c>.trx</c> file.</summary>
    /// <param name="options">CLI options (<c>--in</c>, <c>--out</c>, optional <c>--threads</c>).</param>
    /// <returns>Zero on success.</returns>
    public static int ConvertCommand(Dictionary<string, string> options)
    {
        var inputPath = Require(options, "in");
        var outputPath = Require(options, "out");
        var threadsArg = options.GetValueOrDefault("threads", "");
        var raw = File.ReadAllBytes(inputPath);
        var trx = ConvertNxtrToTraceX(raw, ParseThreadsSpec(threadsArg));
        var dir = Path.GetDirectoryName(Path.GetFullPath(outputPath));
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        File.WriteAllBytes(outputPath, trx);
        Console.WriteLine($"TraceX written: {outputPath} ({trx.Length} bytes)");
        return 0;
    }

    /// <summary>CLI handler for <c>tracex-inspect</c>: validates a <c>.trx</c> file, prints an ASCII thread timeline, and optionally writes an interactive HTML Thread Viewer.</summary>
    /// <param name="options">CLI options (<c>--in</c>, optional <c>--html</c>).</param>
    /// <returns>Zero on success.</returns>
    public static int InspectCommand(Dictionary<string, string> options)
    {
        var inputPath = Require(options, "in");
        var doc = ParseTraceX(File.ReadAllBytes(inputPath));
        Console.Write(RenderAsciiTimeline(doc));
        if (options.TryGetValue("html", out var htmlPath) && !string.IsNullOrWhiteSpace(htmlPath))
        {
            var dir = Path.GetDirectoryName(Path.GetFullPath(htmlPath));
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            File.WriteAllText(htmlPath, RenderHtmlViewer(doc, Path.GetFileName(inputPath)), new UTF8Encoding(false));
            Console.WriteLine($"HTML Thread Viewer written: {htmlPath}");
        }
        return 0;
    }

    /// <summary>Converts a serialized NexRT <c>TraceRing</c> (NXTR v1) byte buffer into a valid little-endian TraceX <c>.trx</c> image.</summary>
    /// <param name="nxtrBytes">Raw NXTR binary payload.</param>
    /// <param name="threads">Optional thread slot metadata (<c>slot</c>, <c>name</c>, NexRT <c>priority</c>).</param>
    /// <returns>Little-endian TraceX <c>.trx</c> bytes.</returns>
    internal static byte[] ConvertNxtrToTraceX(ReadOnlySpan<byte> nxtrBytes, IReadOnlyList<(uint Slot, string Name, byte Priority)> threads)
    {
        if (nxtrBytes.Length < 16) throw new InvalidDataException("NXTR buffer too small.");
        uint magic = BinaryPrimitives.ReadUInt32LittleEndian(nxtrBytes[..4]);
        uint version = BinaryPrimitives.ReadUInt32LittleEndian(nxtrBytes.Slice(4, 4));
        uint count = BinaryPrimitives.ReadUInt32LittleEndian(nxtrBytes.Slice(8, 4));
        if (magic != NxtrMagic || version != 1u) throw new InvalidDataException($"Invalid NXTR header: magic=0x{magic:X8}, version={version}.");
        if (16L + count * 16L > nxtrBytes.Length) throw new InvalidDataException("NXTR buffer truncated.");

        int objCount = Math.Max(1, Math.Max(threads.Count, 1));
        int evCap = Math.Max(4, (int)count);
        const uint baseAddr = 0x10000000u;
        const int objEntryBytes = 16 + DefaultNameBytes;
        int regBytes = objCount * objEntryBytes;
        int evBytes = evCap * EventBytes;
        var outBuf = new byte[HeaderBytes + regBytes + evBytes];
        var span = outBuf.AsSpan();

        uint regStart = baseAddr + (uint)HeaderBytes;
        uint regEnd = regStart + (uint)regBytes;
        uint bufStart = regEnd;
        uint bufEnd = bufStart + (uint)evBytes;
        uint writeIdx = count % (uint)evCap;
        uint bufCur = bufStart + writeIdx * (uint)EventBytes;

        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(0, 4), TraceXMagicLe);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(4, 4), 0xFFFFFFFFu);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(8, 4), baseAddr);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(12, 4), regStart);
        BinaryPrimitives.WriteUInt16LittleEndian(span.Slice(16, 2), 0);
        BinaryPrimitives.WriteUInt16LittleEndian(span.Slice(18, 2), DefaultNameBytes);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(20, 4), regEnd);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(24, 4), bufStart);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(28, 4), bufEnd);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(32, 4), bufCur);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(36, 4), TraceXReserved2);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(40, 4), TraceXReserved3);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(44, 4), TraceXReserved4);

        var slotToPtr = new Dictionary<uint, (uint Ptr, uint TxPrio)>();
        for (int i = 0; i < objCount; i++)
        {
            int off = HeaderBytes + i * objEntryBytes;
            span[off] = 1; // available
        }
        for (int i = 0; i < threads.Count; i++)
        {
            var t = threads[i];
            int off = HeaderBytes + i * objEntryBytes;
            uint tPtr = 0x20000000u + (uint)i * 0x100u;
            uint txPrio = (uint)(255 - t.Priority);
            slotToPtr[t.Slot] = (tPtr, txPrio);
            span[off] = 0; // in use
            span[off + 1] = 1; // TX_TRACE_OBJECT_TYPE_THREAD
            span[off + 2] = (byte)(0x80u | ((txPrio >> 8) & 0x03u));
            span[off + 3] = (byte)(txPrio & 0xFFu);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(off + 4, 4), tPtr);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(off + 8, 4), 0x30000000u + (uint)i * 0x1000u);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(off + 12, 4), 1024u);
            var nameBytes = Encoding.ASCII.GetBytes(t.Name);
            int copyLen = Math.Min(nameBytes.Length, DefaultNameBytes - 1);
            nameBytes.AsSpan(0, copyLen).CopyTo(span.Slice(off + 16, copyLen));
        }

        // Pre-mark all event slots invalid.
        for (int i = 0; i < evCap; i++)
        {
            int off = HeaderBytes + regBytes + i * EventBytes;
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(off + 8, 4), TraceXInvalidEvent);
        }

        uint currentPtr = TraceXInitThreadPtr;
        uint currentTxPrio = 0;
        for (uint i = 0; i < count; i++)
        {
            int srcOff = 16 + (int)i * 16;
            ulong ts64 = BinaryPrimitives.ReadUInt64LittleEndian(nxtrBytes.Slice(srcOff, 8));
            ushort evId = BinaryPrimitives.ReadUInt16LittleEndian(nxtrBytes.Slice(srcOff + 8, 2));
            ushort cpu = BinaryPrimitives.ReadUInt16LittleEndian(nxtrBytes.Slice(srcOff + 10, 2));
            uint arg = BinaryPrimitives.ReadUInt32LittleEndian(nxtrBytes.Slice(srcOff + 12, 4));
            uint ts = (uint)(ts64 & 0xFFFFFFFFu);

            uint txEv;
            uint tPtr = currentPtr;
            uint prioField;
            uint i1 = arg, i2 = cpu, i3 = 0, i4 = 0;

            if (evId == 0x0004u) { txEv = 3u; tPtr = TraceXIsrThreadPtr; prioField = currentPtr; i1 = 0; i2 = arg; i3 = cpu; }
            else if (evId == 0x0005u) { txEv = 4u; tPtr = TraceXIsrThreadPtr; prioField = currentPtr; i1 = 0; i2 = arg; i3 = cpu; }
            else if (evId == 0x0002u)
            {
                txEv = 1u;
                if (slotToPtr.TryGetValue(arg, out var info)) { currentPtr = info.Ptr; currentTxPrio = info.TxPrio; }
                tPtr = currentPtr;
                prioField = 0x80000000u | (currentTxPrio << 16) | currentTxPrio;
                i1 = currentPtr;
            }
            else if (evId == 0x0003u)
            {
                txEv = 112u;
                prioField = 0x80000000u | (currentTxPrio << 16) | currentTxPrio;
            }
            else if (evId == 0x000Cu)
            {
                txEv = 2u;
                tPtr = TraceXInitThreadPtr;
                prioField = 0;
            }
            else if (evId == 0x000Eu)
            {
                txEv = 107u;
                uint slot = (arg >> 16) & 0xFFFFu;
                if (slotToPtr.TryGetValue(slot, out var info)) tPtr = info.Ptr;
                prioField = 0x80000000u | (currentTxPrio << 16) | currentTxPrio;
                i1 = tPtr; i2 = arg & 0xFFu; i3 = (arg >> 8) & 0xFFu; i4 = cpu;
            }
            else
            {
                txEv = 4096u + evId;
                prioField = currentPtr == TraceXInitThreadPtr ? 0u : (0x80000000u | (currentTxPrio << 16) | currentTxPrio);
            }

            int dstOff = HeaderBytes + regBytes + (int)i * EventBytes;
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(dstOff, 4), tPtr);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(dstOff + 4, 4), prioField);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(dstOff + 8, 4), txEv);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(dstOff + 12, 4), ts);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(dstOff + 16, 4), i1);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(dstOff + 20, 4), i2);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(dstOff + 24, 4), i3);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(dstOff + 28, 4), i4);
        }
        return outBuf;
    }

    /// <summary>Parses and strictly validates an Eclipse ThreadX TraceX <c>.trx</c> binary image (little- or big-endian).</summary>
    /// <param name="data">Raw <c>.trx</c> bytes.</param>
    /// <returns>Validated trace document with events ordered oldest-to-newest.</returns>
    internal static TraceDocument ParseTraceX(ReadOnlySpan<byte> data)
    {
        if (data.Length < HeaderBytes) throw new InvalidDataException("TraceX file smaller than 48-byte header.");
        uint rawIdLe = BinaryPrimitives.ReadUInt32LittleEndian(data[..4]);
        bool le;
        if (rawIdLe == TraceXMagicLe) le = true;
        else if (rawIdLe == TraceXMagicBe) le = false;
        else throw new InvalidDataException($"Invalid TraceX magic ID: 0x{rawIdLe:X8}.");

        static uint R32(ReadOnlySpan<byte> src, bool little, int off) => little
            ? BinaryPrimitives.ReadUInt32LittleEndian(src.Slice(off, 4))
            : BinaryPrimitives.ReadUInt32BigEndian(src.Slice(off, 4));
        static ushort R16(ReadOnlySpan<byte> src, bool little, int off) => little
            ? BinaryPrimitives.ReadUInt16LittleEndian(src.Slice(off, 2))
            : BinaryPrimitives.ReadUInt16BigEndian(src.Slice(off, 2));

        uint timerMask = R32(data, le, 4);
        uint baseAddr = R32(data, le, 8);
        uint regStart = R32(data, le, 12);
        ushort nameSize = R16(data, le, 18);
        uint regEnd = R32(data, le, 20);
        uint bufStart = R32(data, le, 24);
        uint bufEnd = R32(data, le, 28);
        uint bufCur = R32(data, le, 32);
        uint r2 = R32(data, le, 36), r3 = R32(data, le, 40), r4 = R32(data, le, 44);

        if (nameSize == 0 || nameSize >= 64) throw new InvalidDataException($"Invalid TraceX object_name_size: {nameSize}.");
        if (r2 != TraceXReserved2 || r3 != TraceXReserved3 || r4 != TraceXReserved4)
            throw new InvalidDataException("TraceX header sentinel words mismatch (expected AAAAAAAA/BBBBBBBB/CCCCCCCC).");
        if (regEnd <= regStart || bufEnd <= bufStart || regStart < baseAddr || bufStart < baseAddr)
            throw new InvalidDataException("TraceX header address range invalid.");

        long regOff = (long)regStart - baseAddr;
        long regBytes = (long)regEnd - regStart;
        long bufOff = (long)bufStart - baseAddr;
        long bufBytes = (long)bufEnd - bufStart;
        int objEntrySize = 16 + nameSize;
        if (regOff + regBytes > data.Length || bufOff + bufBytes > data.Length)
            throw new InvalidDataException("TraceX file truncated relative to header pointers.");
        if (regBytes % objEntrySize != 0 || bufBytes % EventBytes != 0)
            throw new InvalidDataException("TraceX registry or event region size not aligned to entry size.");

        var objects = new List<TraceObject>();
        int objCount = (int)(regBytes / objEntrySize);
        for (int i = 0; i < objCount; i++)
        {
            int o = (int)regOff + i * objEntrySize;
            byte avail = data[o];
            byte type = data[o + 1];
            byte res1 = data[o + 2];
            byte res2 = data[o + 3];
            uint ptr = R32(data, le, o + 4);
            uint p1 = R32(data, le, o + 8);
            uint p2 = R32(data, le, o + 12);
            if (avail == 0 && type != 0 && ptr != 0)
            {
                var nameSpan = data.Slice(o + 16, nameSize);
                int nul = nameSpan.IndexOf((byte)0);
                if (nul >= 0) nameSpan = nameSpan[..nul];
                uint prio = (type == 1 && (res1 & 0x80) != 0) ? (uint)(((res1 & 0x03) << 8) | res2) : 0u;
                objects.Add(new TraceObject(type, ptr, prio, p1, p2, Encoding.ASCII.GetString(nameSpan)));
            }
        }

        int evCount = (int)(bufBytes / EventBytes);
        int startIdx = (bufCur >= bufStart && bufCur < bufEnd && (bufCur - bufStart) % EventBytes == 0)
            ? (int)((bufCur - bufStart) / EventBytes) : 0;
        var events = new List<TraceEvent>(evCount);
        for (int step = 0; step < evCount; step++)
        {
            int idx = (startIdx + step) % evCount;
            int e = (int)bufOff + idx * EventBytes;
            uint tPtr = R32(data, le, e);
            uint prioField = R32(data, le, e + 4);
            uint evId = R32(data, le, e + 8);
            uint ts = R32(data, le, e + 12) & timerMask;
            if (tPtr == 0 || evId == TraceXInvalidEvent) continue;
            events.Add(new TraceEvent(tPtr, prioField, evId, ts, R32(data, le, e + 16), R32(data, le, e + 20), R32(data, le, e + 24), R32(data, le, e + 28)));
        }
        return new TraceDocument(le, timerMask, baseAddr, nameSize, objects.ToArray(), events.ToArray());
    }

    /// <summary>Renders a human-readable ASCII summary and thread execution timeline for terminal inspection.</summary>
    internal static string RenderAsciiTimeline(TraceDocument doc)
    {
        var names = new Dictionary<uint, string>();
        foreach (var o in doc.Objects) names[o.Pointer] = o.Name;

        string Label(uint ptr) =>
            ptr == TraceXIsrThreadPtr ? "[ISR]" :
            ptr == TraceXInitThreadPtr ? "[INIT]" :
            names.TryGetValue(ptr, out var n) && !string.IsNullOrEmpty(n) ? n : $"0x{ptr:X8}";

        var sb = new StringBuilder();
        sb.AppendLine($"TraceX Valid ({(doc.LittleEndian ? "LE" : "BE")}): base=0x{doc.BaseAddress:X8} mask=0x{doc.TimerMask:X8} objects={doc.Objects.Length} events={doc.Events.Length}");
        sb.AppendLine("Objects:");
        foreach (var o in doc.Objects)
        {
            string kind = o.Type switch { 1 => "THREAD", 2 => "TIMER", 3 => "QUEUE", 4 => "SEM", 5 => "MUTEX", 6 => "FLAGS", 7 => "BLKPOOL", 8 => "BYTEPOOL", _ => $"TYPE{o.Type}" };
            sb.AppendLine($"  {kind,-8} 0x{o.Pointer:X8} prio={o.Priority,3} name={o.Name}");
        }
        var counts = new Dictionary<string, int>(StringComparer.Ordinal);
        sb.AppendLine("Timeline (oldest -> newest, up to 64 shown):");
        int limit = Math.Min(doc.Events.Length, 64);
        for (int i = 0; i < doc.Events.Length; i++)
        {
            var ev = doc.Events[i];
            string who = Label(ev.ThreadPtr);
            counts[who] = counts.GetValueOrDefault(who) + 1;
            if (i < limit)
                sb.AppendLine($"  {ev.Timestamp,10} | {who,-16} | {EventName(ev.EventId),-22} | i1=0x{ev.Info1:X} i2=0x{ev.Info2:X} i3=0x{ev.Info3:X}");
        }
        sb.AppendLine("Counts:");
        foreach (var kv in counts.OrderBy(k => k.Key, StringComparer.Ordinal))
            sb.AppendLine($"  {kv.Key,-16}: {kv.Value}");
        return sb.ToString();
    }

    /// <summary>Renders a self-contained interactive HTML Thread Viewer (no external assets or network calls).</summary>
    internal static string RenderHtmlViewer(TraceDocument doc, string title)
    {
        var names = doc.Objects.ToDictionary(o => o.Pointer, o => o.Name);
        string Lane(uint ptr) =>
            ptr == TraceXIsrThreadPtr ? "[ISR]" :
            ptr == TraceXInitThreadPtr ? "[INIT]" :
            names.TryGetValue(ptr, out var n) && !string.IsNullOrEmpty(n) ? n : $"0x{ptr:X8}";

        var lanes = doc.Events.Select(e => Lane(e.ThreadPtr))
            .Concat(doc.Objects.Where(o => o.Type == 1).Select(o => o.Name))
            .Distinct(StringComparer.Ordinal).OrderBy(s => s, StringComparer.Ordinal).ToArray();
        var laneIndex = lanes.Select((s, i) => (s, i)).ToDictionary(x => x.s, x => x.i, StringComparer.Ordinal);

        var sb = new StringBuilder();
        sb.AppendLine("<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">");
        sb.AppendLine($"<title>NexRT Thread Viewer — {WebUtility.HtmlEncode(title)}</title>");
        sb.AppendLine("<style>body{font-family:system-ui,sans-serif;background:#0f172a;color:#e2e8f0;margin:0;padding:16px}h1{margin:0 0 8px;font-size:18px}.bar{display:flex;gap:12px;align-items:center;margin-bottom:12px;font-size:13px}.wrap{overflow:auto;border:1px solid #334155;border-radius:8px;background:#020617}table{width:100%;border-collapse:collapse;margin-top:12px;font-size:12px}th,td{padding:4px 8px;border-bottom:1px solid #1e293b;text-align:left}input[type=range]{width:180px}#detail{margin-top:8px;padding:8px;background:#1e293b;border-radius:6px;font-family:monospace;font-size:12px}</style></head><body>");
        sb.AppendLine($"<h1>NexRT / TraceX Thread Viewer &mdash; {WebUtility.HtmlEncode(title)}</h1>");
        sb.AppendLine($"<div class=\"bar\"><span>Endian: {(doc.LittleEndian ? "LE" : "BE")}</span><span>Objects: {doc.Objects.Length}</span><span>Events: {doc.Events.Length}</span><label>Zoom <input id=\"zoom\" type=\"range\" min=\"1\" max=\"16\" value=\"2\"></label></div>");
        sb.AppendLine("<div class=\"wrap\"><canvas id=\"cv\" height=\"280\"></canvas></div><div id=\"detail\">Click an event marker on the timeline to inspect details.</div>");
        sb.AppendLine("<script>const LANES=[");
        for (int i = 0; i < lanes.Length; i++) sb.Append(i > 0 ? "," : "").Append(JsonString(lanes[i]));
        sb.AppendLine("];const EVENTS=[");
        for (int i = 0; i < doc.Events.Length; i++)
        {
            var e = doc.Events[i];
            int l = laneIndex[Lane(e.ThreadPtr)];
            sb.Append(i > 0 ? "," : "").Append($"[{l},{e.Timestamp},{e.EventId},{JsonString(EventName(e.EventId))},{e.Info1},{e.Info2},{e.Info3},{e.Info4}]");
        }
        sb.AppendLine("];const COLORS=['#38bdf8','#34d399','#fbbf24','#f472b6','#a78bfa','#fb7185','#2dd4bf','#f97316'];const cv=document.getElementById('cv'),ctx=cv.getContext('2d'),zoom=document.getElementById('zoom'),det=document.getElementById('detail');let pts=[];function draw(){const z=+zoom.value,rowH=34,padL=140,w=Math.max(960,padL+EVENTS.length*14*z+40),h=Math.max(120,LANES.length*rowH+44);cv.width=w;cv.height=h;ctx.fillStyle='#020617';ctx.fillRect(0,0,w,h);ctx.font='12px monospace';pts=[];const t0=EVENTS.length?EVENTS[0][1]:0,t1=EVENTS.length?EVENTS[EVENTS.length-1][1]:1,dt=Math.max(1,t1-t0);LANES.forEach((n,i)=>{const y=24+i*rowH;ctx.fillStyle=i%2?'#0f172a':'#111827';ctx.fillRect(0,y,w,rowH);ctx.fillStyle='#cbd5e1';ctx.fillText(n,10,y+21);});EVENTS.forEach((e,idx)=>{const x=padL+Math.round(((e[1]-t0)/dt)*(w-padL-28));const y=24+e[0]*rowH+6;ctx.fillStyle=COLORS[e[0]%COLORS.length];ctx.fillRect(x,y,8,rowH-12);pts.push([x,y,8,rowH-12,e,idx]);});}cv.onclick=ev=>{const r=cv.getBoundingClientRect(),x=ev.clientX-r.left,y=ev.clientY-r.top;for(const p of pts){if(x>=p[0]&&x<=p[0]+p[2]&&y>=p[1]&&y<=p[1]+p[3]){const e=p[4];det.textContent=`#${p[5]} t=${e[1]} lane=${LANES[e[0]]} event=${e[3]} (${e[2]}) info=[0x${e[4].toString(16)}, 0x${e[5].toString(16)}, 0x${e[6].toString(16)}, 0x${e[7].toString(16)}]`;return;}}};zoom.oninput=draw;draw();</script>");
        sb.AppendLine("<table><thead><tr><th>#</th><th>Time</th><th>Lane</th><th>Event</th><th>Info1</th><th>Info2</th></tr></thead><tbody>");
        foreach (var (ev, idx) in doc.Events.Take(200).Select((e, i) => (e, i)))
            sb.AppendLine($"<tr><td>{idx}</td><td>{ev.Timestamp}</td><td>{WebUtility.HtmlEncode(Lane(ev.ThreadPtr))}</td><td>{WebUtility.HtmlEncode(EventName(ev.EventId))}</td><td>0x{ev.Info1:X}</td><td>0x{ev.Info2:X}</td></tr>");
        sb.AppendLine("</tbody></table></body></html>");
        return sb.ToString();
    }

    private static string JsonString(string s) => "\"" + s.Replace("\\", "\\\\").Replace("\"", "\\\"").Replace("<", "\\u003C") + "\"";

    private static string EventName(uint id) => id switch
    {
        1u => "THREAD_RESUME",
        2u => "THREAD_SUSPEND",
        3u => "ISR_ENTER",
        4u => "ISR_EXIT",
        5u => "TIME_SLICE",
        52u => "MUTEX_GET",
        57u => "MUTEX_PUT",
        68u => "QUEUE_RECEIVE",
        69u => "QUEUE_SEND",
        83u => "SEMAPHORE_GET",
        88u => "SEMAPHORE_PUT",
        107u => "PREEMPTION_CHANGE",
        108u => "PRIORITY_CHANGE",
        109u => "RELINQUISH",
        112u => "THREAD_SLEEP",
        4096u + 0x0001u => "NX_BOOT",
        4096u + 0x0006u => "NX_DEADLINE_MISS",
        4096u + 0x0007u => "NX_WATCHDOG_FAULT",
        4096u + 0x000Du => "NX_STARVATION",
        _ => id >= 4096u ? $"USER_{id - 4096u}" : $"TX_EV_{id}",
    };

    private static List<(uint Slot, string Name, byte Priority)> ParseThreadsSpec(string spec)
    {
        var list = new List<(uint, string, byte)>();
        if (string.IsNullOrWhiteSpace(spec)) return list;
        foreach (var entry in spec.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            var p = entry.Split(':');
            if (p.Length != 3 || !uint.TryParse(p[0], out uint slot) || !byte.TryParse(p[2], out byte prio))
                throw new ArgumentException($"Invalid --threads entry '{entry}', expected slot:name:priority.");
            list.Add((slot, p[1], prio));
        }
        return list;
    }

    private static string Require(Dictionary<string, string> options, string key) =>
        options.TryGetValue(key, out var v) && !string.IsNullOrWhiteSpace(v) ? v : throw new ArgumentException($"Missing --{key}.");

    /// <summary>Runs deterministic self-tests for NXTR conversion, LE/BE TraceX parsing, wrap order, HTML generation, and bad-magic rejection.</summary>
    public static void Check()
    {
        // Build a synthetic 4-event NXTR dump.
        var nxtr = new byte[16 + 4 * 16];
        var s = nxtr.AsSpan();
        BinaryPrimitives.WriteUInt32LittleEndian(s[..4], NxtrMagic);
        BinaryPrimitives.WriteUInt32LittleEndian(s.Slice(4, 4), 1u);
        BinaryPrimitives.WriteUInt32LittleEndian(s.Slice(8, 4), 4u);
        BinaryPrimitives.WriteUInt32LittleEndian(s.Slice(12, 4), 4u);
        static void Put(Span<byte> dst, int i, ulong ts, ushort id, ushort cpu, uint arg)
        {
            int o = 16 + i * 16;
            BinaryPrimitives.WriteUInt64LittleEndian(dst.Slice(o, 8), ts);
            BinaryPrimitives.WriteUInt16LittleEndian(dst.Slice(o + 8, 2), id);
            BinaryPrimitives.WriteUInt16LittleEndian(dst.Slice(o + 10, 2), cpu);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(o + 12, 4), arg);
        }
        Put(s, 0, 100, 0x0002, 0, 0);
        Put(s, 1, 150, 0x000E, 0, (0u << 16) | (10u << 8) | 12u);
        Put(s, 2, 200, 0x0004, 0, 7);
        Put(s, 3, 210, 0x0005, 0, 7);

        var trx = ConvertNxtrToTraceX(nxtr, [(0u, "ctrl", 200)]);
        var doc = ParseTraceX(trx);
        if (!doc.LittleEndian || doc.Objects.Length != 1 || doc.Objects[0].Name != "ctrl" || doc.Objects[0].Priority != 55u)
            throw new InvalidOperationException("TraceXTool LE conversion mismatch.");
        if (doc.Events.Length != 4 || doc.Events[0].EventId != 1u || doc.Events[1].EventId != 107u || doc.Events[2].ThreadPtr != TraceXIsrThreadPtr)
            throw new InvalidOperationException("TraceXTool event mapping mismatch.");

        // Flip to big-endian and verify parser handles BE too.
        var be = (byte[])trx.Clone();
        static void Swap32(Span<byte> b, int off) { uint v = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(off, 4)); BinaryPrimitives.WriteUInt32BigEndian(b.Slice(off, 4), v); }
        static void Swap16(Span<byte> b, int off) { ushort v = BinaryPrimitives.ReadUInt16LittleEndian(b.Slice(off, 2)); BinaryPrimitives.WriteUInt16BigEndian(b.Slice(off, 2), v); }
        foreach (int off in new[] { 0, 4, 8, 12, 20, 24, 28, 32, 36, 40, 44 }) Swap32(be, off);
        Swap16(be, 16); Swap16(be, 18);
        Swap32(be, HeaderBytes + 4); Swap32(be, HeaderBytes + 8); Swap32(be, HeaderBytes + 12);
        for (int i = 0; i < 4; i++)
            for (int w = 0; w < 8; w++)
                Swap32(be, HeaderBytes + 48 + i * 32 + w * 4);
        var beDoc = ParseTraceX(be);
        if (beDoc.LittleEndian || beDoc.Events.Length != 4) throw new InvalidOperationException("TraceXTool BE parsing mismatch.");

        // Verify HTML & ASCII rendering contain thread name and event labels.
        if (!RenderAsciiTimeline(doc).Contains("PREEMPTION_CHANGE", StringComparison.Ordinal))
            throw new InvalidOperationException("TraceXTool ASCII timeline missing expected event.");
        if (!RenderHtmlViewer(doc, "selftest").Contains("ctrl", StringComparison.Ordinal))
            throw new InvalidOperationException("TraceXTool HTML viewer missing thread name.");

        // Verify bad magic is rejected.
        var bad = (byte[])trx.Clone();
        bad[0] ^= 0xFF;
        bool rejected = false;
        try { _ = ParseTraceX(bad); } catch (InvalidDataException) { rejected = true; }
        if (!rejected) throw new InvalidOperationException("TraceXTool accepted corrupted magic.");
    }
}
