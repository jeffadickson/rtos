using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;

/// <summary>Packs ELF32 EM_Z80 firmware images into split 32 KiB + 16 KiB Verilog $readmemh ROM files.</summary>
internal static class RomPacker
{
    /// <summary>ELF machine ID for Zilog Z80.</summary>
    private const ushort ElfMachineZ80 = 220;
    /// <summary>ELF program header type for loadable segments.</summary>
    private const uint PtLoad = 1;
    /// <summary>Lower ROM bank size (0x0000..0x7FFF, 32 KiB).</summary>
    internal const int RomLoBytes = 32768;
    /// <summary>Upper ROM bank size (0x8000..0xBFFF, 16 KiB).</summary>
    internal const int RomHiBytes = 16384;
    /// <summary>Total Tang Nano 20K Z80 ROM capacity (48 KiB).</summary>
    internal const int RomTotalBytes = RomLoBytes + RomHiBytes;

    /// <summary>Reads an ELF32 EM_Z80 executable and emits rom_lo.hex, rom_hi.hex, and rom_48k.bin.</summary>
    /// <param name="elfPath">Path to the linked EM_Z80 ELF executable.</param>
    /// <param name="outputDir">Directory where ROM images will be written.</param>
    public static void Pack(string elfPath, string outputDir)
    {
        byte[] elf = File.ReadAllBytes(elfPath);
        (byte[] rom, int usedBytes) = ExtractRom(elf);

        Directory.CreateDirectory(outputDir);
        string loPath = Path.Combine(outputDir, "rom_lo.hex");
        string hiPath = Path.Combine(outputDir, "rom_hi.hex");
        string binPath = Path.Combine(outputDir, "rom_48k.bin");

        WriteHex(loPath, rom.AsSpan(0, RomLoBytes));
        WriteHex(hiPath, rom.AsSpan(RomLoBytes, RomHiBytes));
        File.WriteAllBytes(binPath, rom);

        string sha256 = Convert.ToHexStringLower(SHA256.HashData(rom));
        Console.WriteLine($"ROM packed: used={usedBytes}/{RomTotalBytes} bytes (lo=32768, hi=16384) sha256={sha256}");
        Console.WriteLine($"  {loPath}");
        Console.WriteLine($"  {hiPath}");
        Console.WriteLine($"  {binPath}");
    }

    /// <summary>Extracts PT_LOAD segments by physical load address (p_paddr) into a 48 KiB zero-filled ROM buffer.</summary>
    /// <param name="elf">Raw ELF32 EM_Z80 file bytes.</param>
    /// <returns>The 48 KiB ROM image and highest exclusive byte offset written.</returns>
    internal static (byte[] Rom, int UsedBytes) ExtractRom(ReadOnlySpan<byte> elf)
    {
        if (elf.Length < 52 || elf[0] != 0x7F || elf[1] != (byte)'E' || elf[2] != (byte)'L' || elf[3] != (byte)'F')
            throw new InvalidDataException("Input is not a valid ELF32 image.");
        if (elf[4] != 1 || elf[5] != 1)
            throw new InvalidDataException("Expected 32-bit little-endian ELF image.");

        ushort eType = BinaryPrimitives.ReadUInt16LittleEndian(elf.Slice(16, 2));
        ushort eMachine = BinaryPrimitives.ReadUInt16LittleEndian(elf.Slice(18, 2));
        uint ePhoff = BinaryPrimitives.ReadUInt32LittleEndian(elf.Slice(28, 4));
        ushort ePhentsize = BinaryPrimitives.ReadUInt16LittleEndian(elf.Slice(42, 2));
        ushort ePhnum = BinaryPrimitives.ReadUInt16LittleEndian(elf.Slice(44, 2));

        if (eType != 2 || eMachine != ElfMachineZ80)
            throw new InvalidDataException($"Expected ET_EXEC EM_Z80 ({ElfMachineZ80}), got type={eType} machine={eMachine}.");
        if (ePhentsize < 32)
            throw new InvalidDataException($"Invalid ELF program header entry size: {ePhentsize}.");

        var rom = new byte[RomTotalBytes];
        int usedBytes = 0;

        for (uint i = 0; i < ePhnum; ++i)
        {
            ulong off = (ulong)ePhoff + (ulong)i * ePhentsize;
            if (off + 32UL > (ulong)elf.Length)
                throw new InvalidDataException($"Truncated ELF program header {i}.");

            ReadOnlySpan<byte> ph = elf.Slice((int)off, 32);
            if (BinaryPrimitives.ReadUInt32LittleEndian(ph.Slice(0, 4)) != PtLoad)
                continue;

            uint pOffset = BinaryPrimitives.ReadUInt32LittleEndian(ph.Slice(4, 4));
            uint pPaddr = BinaryPrimitives.ReadUInt32LittleEndian(ph.Slice(12, 4));
            uint pFilesz = BinaryPrimitives.ReadUInt32LittleEndian(ph.Slice(16, 4));

            if (pFilesz == 0)
                continue;
            if ((ulong)pOffset + pFilesz > (ulong)elf.Length)
                throw new InvalidDataException($"PT_LOAD segment {i} exceeds ELF file length.");
            if ((ulong)pPaddr + pFilesz > RomTotalBytes)
                throw new InvalidDataException($"PT_LOAD segment {i} at p_paddr=0x{pPaddr:X} (size {pFilesz}) overflows 48 KiB ROM (0x0000..0x{RomTotalBytes - 1:X}).");

            elf.Slice((int)pOffset, (int)pFilesz).CopyTo(rom.AsSpan((int)pPaddr, (int)pFilesz));
            int end = (int)(pPaddr + pFilesz);
            if (end > usedBytes)
                usedBytes = end;
        }

        if (usedBytes == 0)
            throw new InvalidDataException("ELF image contains no loadable ROM payload.");

        return (rom, usedBytes);
    }

    /// <summary>Writes bytes as exact uppercase two-digit hexadecimal lines for $readmemh.</summary>
    private static void WriteHex(string path, ReadOnlySpan<byte> bytes)
    {
        var sb = new StringBuilder(bytes.Length * 3);
        foreach (byte b in bytes)
        {
            sb.Append(b.ToString("X2"));
            sb.Append('\n');
        }
        File.WriteAllText(path, sb.ToString());
    }

    /// <summary>Verifies split p_paddr/p_vaddr placement, exact output sizing, and ROM overflow rejection.</summary>
    public static void SelfTest()
    {
        byte[] BuildElf(params (uint Vaddr, uint Paddr, byte[] Data)[] segments)
        {
            const int ehdr = 52;
            const int phdr = 32;
            int dataOffset = ehdr + segments.Length * phdr;
            using var ms = new MemoryStream();
            Span<byte> hdr = stackalloc byte[ehdr];
            hdr.Clear();
            hdr[0] = 0x7F;
            hdr[1] = (byte)'E';
            hdr[2] = (byte)'L';
            hdr[3] = (byte)'F';
            hdr[4] = 1; // ELFCLASS32
            hdr[5] = 1; // ELFDATA2LSB
            BinaryPrimitives.WriteUInt16LittleEndian(hdr.Slice(16, 2), 2); // ET_EXEC
            BinaryPrimitives.WriteUInt16LittleEndian(hdr.Slice(18, 2), ElfMachineZ80);
            BinaryPrimitives.WriteUInt32LittleEndian(hdr.Slice(28, 4), ehdr);
            BinaryPrimitives.WriteUInt16LittleEndian(hdr.Slice(42, 2), phdr);
            BinaryPrimitives.WriteUInt16LittleEndian(hdr.Slice(44, 2), (ushort)segments.Length);
            ms.Write(hdr);

            int cur = dataOffset;
            Span<byte> p = stackalloc byte[phdr];
            foreach (var seg in segments)
            {
                p.Clear();
                BinaryPrimitives.WriteUInt32LittleEndian(p.Slice(0, 4), PtLoad);
                BinaryPrimitives.WriteUInt32LittleEndian(p.Slice(4, 4), (uint)cur);
                BinaryPrimitives.WriteUInt32LittleEndian(p.Slice(8, 4), seg.Vaddr);
                BinaryPrimitives.WriteUInt32LittleEndian(p.Slice(12, 4), seg.Paddr);
                BinaryPrimitives.WriteUInt32LittleEndian(p.Slice(16, 4), (uint)seg.Data.Length);
                BinaryPrimitives.WriteUInt32LittleEndian(p.Slice(20, 4), (uint)seg.Data.Length);
                ms.Write(p);
                cur += seg.Data.Length;
            }
            foreach (var seg in segments)
                ms.Write(seg.Data);
            return ms.ToArray();
        }

        // Valid ELF with .text in ROM and .data mapped to RAM VMA 0xC000 but loaded at ROM LMA 0x0100.
        byte[] valid = BuildElf(
            (0x0000u, 0x0000u, [0xF3, 0xED, 0x56]),
            (0xC000u, 0x0100u, [0x34, 0x12, 0x5A, 0xA5]));
        (byte[] rom, int used) = ExtractRom(valid);
        if (rom.Length != RomTotalBytes || used != 0x0104)
            throw new IOException($"Unexpected packed ROM extent: len={rom.Length} used={used}");
        if (rom[0] != 0xF3 || rom[1] != 0xED || rom[2] != 0x56)
            throw new IOException("ROM vector bytes mismatch.");
        if (rom[0x0100] != 0x34 || rom[0x0101] != 0x12 || rom[0x0102] != 0x5A || rom[0x0103] != 0xA5)
            throw new IOException("Split .data LMA bytes were not loaded at p_paddr.");

        // Verify Pack emits exact line counts.
        string temp = Path.Combine(Path.GetTempPath(), "nexrt-z80-rom-test-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(temp);
            string elfPath = Path.Combine(temp, "test.elf");
            string outDir = Path.Combine(temp, "rom");
            File.WriteAllBytes(elfPath, valid);
            Pack(elfPath, outDir);
            int loLines = File.ReadLines(Path.Combine(outDir, "rom_lo.hex")).Count();
            int hiLines = File.ReadLines(Path.Combine(outDir, "rom_hi.hex")).Count();
            long binLen = new FileInfo(Path.Combine(outDir, "rom_48k.bin")).Length;
            if (loLines != RomLoBytes || hiLines != RomHiBytes || binLen != RomTotalBytes)
                throw new IOException($"Unexpected ROM output sizes: lo={loLines} hi={hiLines} bin={binLen}");
        }
        finally
        {
            if (Directory.Exists(temp))
                Directory.Delete(temp, recursive: true);
        }

        // Verify overflow past 48 KiB is rejected.
        byte[] overflow = BuildElf((0xBFEEu, 0xBFEEu, new byte[20]));
        bool rejected = false;
        try { _ = ExtractRom(overflow); }
        catch (InvalidDataException) { rejected = true; }
        if (!rejected)
            throw new IOException("ROM overflow segment was not rejected.");

        Console.WriteLine("PASS: Z80 ROM packer split LMA placement, exact hex sizing, and overflow rejection.");
    }
}
