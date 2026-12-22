using System.Buffers.Binary;
using System.Security.Cryptography;

namespace Rtos.Tools;

/// <summary>Packs an ELF32 EM_XTENSA firmware image into an ESP32-S3 ROM-bootable binary.</summary>
internal static class EspImageBuilder
{
    private const ushort EmXtensa = 94;
    private const uint PtLoad = 1;
    private const ushort Esp32S3ChipId = 0x0009;
    private const byte ImageMagic = 0xE9;
    private const byte ChecksumSeed = 0xEF;

    /// <summary>Builds an ESP32-S3 flashable image (offset 0x0000) from an unstripped ELF32 executable.</summary>
    /// <param name="options">CLI options requiring --elf and --output, with optional --spi-mode and --flash-size-freq.</param>
    /// <returns>Zero on success.</returns>
    public static int Run(Dictionary<string, string> options)
    {
        string elfPath = options.TryGetValue("elf", out var e) && !string.IsNullOrWhiteSpace(e)
            ? e : throw new ArgumentException("Missing --elf.");
        string outPath = options.TryGetValue("output", out var o) && !string.IsNullOrWhiteSpace(o)
            ? o : throw new ArgumentException("Missing --output.");
        byte spiMode = options.TryGetValue("spi-mode", out var m)
            ? Convert.ToByte(m, m.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? 16 : 10)
            : (byte)0x02; // DIO
        byte spiSizeFreq = options.TryGetValue("spi-size-freq", out var sf)
            ? Convert.ToByte(sf, sf.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? 16 : 10)
            : (byte)0x20; // 4 MB, 40 MHz

        byte[] elf = File.ReadAllBytes(elfPath);
        byte[] image = BuildFromElf(elf, spiMode, spiSizeFreq, out int segCount, out uint entry);

        string? dir = Path.GetDirectoryName(Path.GetFullPath(outPath));
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        File.WriteAllBytes(outPath, image);
        Console.WriteLine($"ESP32-S3 image packed: {segCount} segments, {image.Length} bytes, entry=0x{entry:X8}, chip=0x{Esp32S3ChipId:X4}");
        return 0;
    }

    /// <summary>Converts raw ELF32 EM_XTENSA bytes into a checksummed and SHA-256-appended ESP32-S3 ROM image.</summary>
    /// <param name="elf">Input ELF32 bytes.</param>
    /// <param name="spiMode">SPI flash mode byte (0=QIO, 1=QOUT, 2=DIO, 3=DOUT).</param>
    /// <param name="spiSizeFreq">Packed flash size (high nibble) and frequency (low nibble).</param>
    /// <param name="segmentCount">Outputs the number of emitted segments.</param>
    /// <param name="entryAddr">Outputs the entry point address.</param>
    /// <returns>Complete ROM-bootable ESP32-S3 image bytes.</returns>
    public static byte[] BuildFromElf(byte[] elf, byte spiMode, byte spiSizeFreq, out int segmentCount, out uint entryAddr)
    {
        if (elf.Length < 52 || elf[0] != 0x7F || elf[1] != (byte)'E' || elf[2] != (byte)'L' || elf[3] != (byte)'F')
            throw new InvalidDataException("Input is not a valid ELF32 image.");
        if (elf[4] != 1 || elf[5] != 1)
            throw new InvalidDataException("Expected 32-bit little-endian ELF.");
        ushort machine = BinaryPrimitives.ReadUInt16LittleEndian(elf.AsSpan(18, 2));
        if (machine != EmXtensa)
            throw new InvalidDataException($"Expected EM_XTENSA (94), got {machine}.");

        entryAddr = BinaryPrimitives.ReadUInt32LittleEndian(elf.AsSpan(24, 4));
        uint phOff = BinaryPrimitives.ReadUInt32LittleEndian(elf.AsSpan(28, 4));
        ushort phEntSize = BinaryPrimitives.ReadUInt16LittleEndian(elf.AsSpan(42, 2));
        ushort phNum = BinaryPrimitives.ReadUInt16LittleEndian(elf.AsSpan(44, 2));
        if (phEntSize < 32 || (long)phOff + (long)phEntSize * phNum > elf.Length)
            throw new InvalidDataException("Invalid ELF program header table.");

        var segments = new List<(uint Addr, byte[] Data)>();
        for (int i = 0; i < phNum; i++)
        {
            int off = (int)phOff + i * phEntSize;
            uint pType = BinaryPrimitives.ReadUInt32LittleEndian(elf.AsSpan(off, 4));
            if (pType != PtLoad) continue;
            uint pOffset = BinaryPrimitives.ReadUInt32LittleEndian(elf.AsSpan(off + 4, 4));
            uint pPaddr = BinaryPrimitives.ReadUInt32LittleEndian(elf.AsSpan(off + 12, 4));
            uint pFileSz = BinaryPrimitives.ReadUInt32LittleEndian(elf.AsSpan(off + 16, 4));
            if (pFileSz == 0) continue;
            if ((long)pOffset + pFileSz > elf.Length)
                throw new InvalidDataException($"ELF segment {i} exceeds file bounds.");
            uint alignedLen = (pFileSz + 3u) & ~3u;
            var data = new byte[alignedLen];
            Array.Copy(elf, (int)pOffset, data, 0, (int)pFileSz);
            segments.Add((pPaddr, data));
        }

        if (segments.Count == 0 || segments.Count > 16)
            throw new InvalidDataException($"Unsupported segment count: {segments.Count} (must be 1..16).");
        segments.Sort((a, b) => a.Addr.CompareTo(b.Addr));
        segmentCount = segments.Count;

        using var ms = new MemoryStream();
        Span<byte> hdr = stackalloc byte[24];
        hdr.Clear();
        hdr[0] = ImageMagic;
        hdr[1] = (byte)segments.Count;
        hdr[2] = spiMode;
        hdr[3] = spiSizeFreq;
        BinaryPrimitives.WriteUInt32LittleEndian(hdr[4..8], entryAddr);
        hdr[8] = 0xEE; // WP pin disabled (standard default)
        BinaryPrimitives.WriteUInt16LittleEndian(hdr[12..14], Esp32S3ChipId);
        hdr[14] = 0; // min_chip_rev (legacy)
        BinaryPrimitives.WriteUInt16LittleEndian(hdr[15..17], 0);      // min_chip_rev_full
        BinaryPrimitives.WriteUInt16LittleEndian(hdr[17..19], 0xFFFF); // max_chip_rev_full
        hdr[23] = 1; // hash_appended = true (SHA-256)
        ms.Write(hdr);

        byte checksum = ChecksumSeed;
        Span<byte> segHdr = stackalloc byte[8];
        foreach (var (addr, data) in segments)
        {
            BinaryPrimitives.WriteUInt32LittleEndian(segHdr[0..4], addr);
            BinaryPrimitives.WriteUInt32LittleEndian(segHdr[4..8], (uint)data.Length);
            ms.Write(segHdr);
            ms.Write(data);
            foreach (byte b in data) checksum ^= b;
        }

        // Pad with zeros so the single-byte XOR checksum lands at offset (16n + 15).
        int pad = 15 - (int)(ms.Length % 16);
        for (int i = 0; i < pad; i++) ms.WriteByte(0);
        ms.WriteByte(checksum);

        byte[] body = ms.ToArray();
        byte[] digest = SHA256.HashData(body);
        var result = new byte[body.Length + digest.Length];
        Array.Copy(body, 0, result, 0, body.Length);
        Array.Copy(digest, 0, result, body.Length, digest.Length);
        return result;
    }

    /// <summary>Self-tests ESP32-S3 header encoding, segment padding, XOR checksum, and SHA-256 footer.</summary>
    public static void Check()
    {
        var elf = new byte[52 + 32 + 5];
        elf[0] = 0x7F; elf[1] = (byte)'E'; elf[2] = (byte)'L'; elf[3] = (byte)'F';
        elf[4] = 1; elf[5] = 1; elf[6] = 1;
        BinaryPrimitives.WriteUInt16LittleEndian(elf.AsSpan(16, 2), 2);         // ET_EXEC
        BinaryPrimitives.WriteUInt16LittleEndian(elf.AsSpan(18, 2), EmXtensa);  // EM_XTENSA
        BinaryPrimitives.WriteUInt32LittleEndian(elf.AsSpan(24, 4), 0x40374400u);
        BinaryPrimitives.WriteUInt32LittleEndian(elf.AsSpan(28, 4), 52u);       // phoff
        BinaryPrimitives.WriteUInt16LittleEndian(elf.AsSpan(42, 2), 32);        // phentsize
        BinaryPrimitives.WriteUInt16LittleEndian(elf.AsSpan(44, 2), 1);         // phnum
        BinaryPrimitives.WriteUInt32LittleEndian(elf.AsSpan(52, 4), PtLoad);
        BinaryPrimitives.WriteUInt32LittleEndian(elf.AsSpan(56, 4), 84u);       // offset
        BinaryPrimitives.WriteUInt32LittleEndian(elf.AsSpan(64, 4), 0x40374000u); // paddr
        BinaryPrimitives.WriteUInt32LittleEndian(elf.AsSpan(68, 4), 5u);        // filesz (tests 4B align)
        elf[84] = 0x11; elf[85] = 0x22; elf[86] = 0x33; elf[87] = 0x44; elf[88] = 0x55;

        byte[] img = BuildFromElf(elf, 0x02, 0x20, out int segs, out uint entry);
        if (segs != 1 || entry != 0x40374400u) throw new InvalidOperationException("ESP32-S3 header mismatch.");
        if (img[0] != ImageMagic || img[1] != 1 || img[2] != 0x02 || img[3] != 0x20)
            throw new InvalidOperationException("ESP32-S3 main header incorrect.");
        if (BinaryPrimitives.ReadUInt16LittleEndian(img.AsSpan(12, 2)) != Esp32S3ChipId || img[23] != 1)
            throw new InvalidOperationException("ESP32-S3 extended header incorrect.");
        int bodyLen = img.Length - 32;
        if (bodyLen % 16 != 0) throw new InvalidOperationException("ESP32-S3 body not 16-byte aligned.");
        byte expectedXor = ChecksumSeed ^ 0x11 ^ 0x22 ^ 0x33 ^ 0x44 ^ 0x55;
        if (img[bodyLen - 1] != expectedXor) throw new InvalidOperationException("ESP32-S3 XOR checksum mismatch.");
        byte[] sha = SHA256.HashData(img.AsSpan(0, bodyLen));
        if (!sha.AsSpan().SequenceEqual(img.AsSpan(bodyLen, 32)))
            throw new InvalidOperationException("ESP32-S3 SHA-256 footer mismatch.");
        Console.WriteLine("PASS: EspImageBuilder header, alignment, XOR checksum, and SHA-256 self-test");
    }
}
