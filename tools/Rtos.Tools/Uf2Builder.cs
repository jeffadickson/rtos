using System.Buffers.Binary;
using System.Globalization;

namespace Rtos.Tools;

/// <summary>Packs raw RP2350 binary images into UF2 files with optional Errata E10 absolute block.</summary>
internal static class Uf2Builder
{
    private const uint MagicStart0 = 0x0A324655u;
    private const uint MagicStart1 = 0x9E5D5157u;
    private const uint MagicEnd = 0x0AB16F30u;
    private const uint FlagFamilyIdPresent = 0x00002000u;
    private const uint FlagExtensionFlagsPresent = 0x00008000u;
    private const uint FamilyIdAbsolute = 0xE48BFF57u;
    private const uint ExtensionRp2IgnoreBlock = 0x9957E304u;
    private const int BlockSize = 512;
    private const int PageSize = 256;

    /// <summary>Parses CLI arguments and writes a 512-byte-blocked UF2 file.</summary>
    /// <param name="options">Required: input, output, base, family. Optional: e10-abs-addr.</param>
    /// <returns>Zero on success.</returns>
    public static int Run(Dictionary<string, string> options)
    {
        var input = Required(options, "input");
        var output = Required(options, "output");
        uint baseAddr = ParseUInt32(Required(options, "base"));
        uint familyId = ParseUInt32(Required(options, "family"));
        uint e10AbsAddr = options.TryGetValue("e10-abs-addr", out var absStr) ? ParseUInt32(absStr) : 0u;

        var payload = File.ReadAllBytes(input);
        if (payload.Length == 0)
            throw new InvalidDataException("UF2 input binary is empty.");

        var uf2 = Build(payload, baseAddr, familyId, e10AbsAddr);
        var dir = Path.GetDirectoryName(Path.GetFullPath(output));
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        File.WriteAllBytes(output, uf2);

        int totalBlocks = uf2.Length / BlockSize;
        Console.WriteLine($"UF2 packed: {payload.Length} bytes -> {totalBlocks} blocks ({uf2.Length} bytes) base=0x{baseAddr:X8} family=0x{familyId:X8}");
        return 0;
    }

    /// <summary>Builds a UF2 byte array from a raw firmware image.</summary>
    /// <param name="payload">Raw binary image bytes.</param>
    /// <param name="baseAddr">Starting flash/RAM target address (256-byte aligned).</param>
    /// <param name="familyId">UF2 family identifier (e.g. 0xE48BFF59 for RP2350 ARM-S).</param>
    /// <param name="e10AbsAddr">Optional RP2350-E10 absolute ignore-block target address (0 omits).</param>
    /// <returns>Concatenated 512-byte UF2 blocks.</returns>
    public static byte[] Build(ReadOnlySpan<byte> payload, uint baseAddr, uint familyId, uint e10AbsAddr = 0u)
    {
        if (payload.Length == 0)
            throw new ArgumentException("Payload must be non-empty.", nameof(payload));
        if ((baseAddr & (PageSize - 1u)) != 0u)
            throw new ArgumentException("Base address must be 256-byte aligned.", nameof(baseAddr));

        int dataBlocks = (payload.Length + PageSize - 1) / PageSize;
        bool includeE10 = e10AbsAddr != 0u && familyId != FamilyIdAbsolute;
        int totalOutputBlocks = dataBlocks + (includeE10 ? 1 : 0);
        var output = new byte[totalOutputBlocks * BlockSize];
        int cursor = 0;

        if (includeE10)
        {
            var e10 = output.AsSpan(cursor, BlockSize);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[0..4], MagicStart0);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[4..8], MagicStart1);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[8..12], FlagFamilyIdPresent | FlagExtensionFlagsPresent);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[12..16], e10AbsAddr);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[16..20], PageSize);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[20..24], 0u);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[24..28], 2u);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[28..32], FamilyIdAbsolute);
            e10.Slice(32, PageSize).Fill(0xEF);
            BinaryPrimitives.WriteUInt32LittleEndian(e10.Slice(32 + PageSize, 4), ExtensionRp2IgnoreBlock);
            BinaryPrimitives.WriteUInt32LittleEndian(e10[508..512], MagicEnd);
            cursor += BlockSize;
        }

        for (int i = 0; i < dataBlocks; i++)
        {
            var block = output.AsSpan(cursor, BlockSize);
            int srcOffset = i * PageSize;
            int chunk = Math.Min(PageSize, payload.Length - srcOffset);

            BinaryPrimitives.WriteUInt32LittleEndian(block[0..4], MagicStart0);
            BinaryPrimitives.WriteUInt32LittleEndian(block[4..8], MagicStart1);
            BinaryPrimitives.WriteUInt32LittleEndian(block[8..12], FlagFamilyIdPresent);
            BinaryPrimitives.WriteUInt32LittleEndian(block[12..16], baseAddr + (uint)(i * PageSize));
            BinaryPrimitives.WriteUInt32LittleEndian(block[16..20], PageSize);
            BinaryPrimitives.WriteUInt32LittleEndian(block[20..24], (uint)i);
            BinaryPrimitives.WriteUInt32LittleEndian(block[24..28], (uint)dataBlocks);
            BinaryPrimitives.WriteUInt32LittleEndian(block[28..32], familyId);
            payload.Slice(srcOffset, chunk).CopyTo(block.Slice(32, chunk));
            BinaryPrimitives.WriteUInt32LittleEndian(block[508..512], MagicEnd);
            cursor += BlockSize;
        }

        return output;
    }

    /// <summary>Verifies UF2 block headers, RP2350-E10 prefix block, addressing, and payload round-trip.</summary>
    public static void Check()
    {
        var sample = new byte[300];
        for (int i = 0; i < sample.Length; i++) sample[i] = (byte)(i * 37 + 11);

        var uf2 = Build(sample, 0x10000000u, 0xE48BFF59u, 0x10FFFF00u);
        if (uf2.Length != 3 * BlockSize)
            throw new InvalidOperationException($"Unexpected UF2 size: {uf2.Length}");

        // Validate RP2350-E10 ignore block.
        var b0 = uf2.AsSpan(0, BlockSize);
        if (BinaryPrimitives.ReadUInt32LittleEndian(b0[0..4]) != MagicStart0 ||
            BinaryPrimitives.ReadUInt32LittleEndian(b0[4..8]) != MagicStart1 ||
            BinaryPrimitives.ReadUInt32LittleEndian(b0[8..12]) != (FlagFamilyIdPresent | FlagExtensionFlagsPresent) ||
            BinaryPrimitives.ReadUInt32LittleEndian(b0[12..16]) != 0x10FFFF00u ||
            BinaryPrimitives.ReadUInt32LittleEndian(b0[24..28]) != 2u ||
            BinaryPrimitives.ReadUInt32LittleEndian(b0[28..32]) != FamilyIdAbsolute ||
            b0[32] != 0xEF || b0[32 + PageSize - 1] != 0xEF ||
            BinaryPrimitives.ReadUInt32LittleEndian(b0.Slice(32 + PageSize, 4)) != ExtensionRp2IgnoreBlock ||
            BinaryPrimitives.ReadUInt32LittleEndian(b0[508..512]) != MagicEnd)
        {
            throw new InvalidOperationException("RP2350-E10 UF2 prefix validation failed.");
        }

        // Validate data blocks and payload round-trip.
        for (int i = 0; i < 2; i++)
        {
            var blk = uf2.AsSpan((i + 1) * BlockSize, BlockSize);
            if (BinaryPrimitives.ReadUInt32LittleEndian(blk[0..4]) != MagicStart0 ||
                BinaryPrimitives.ReadUInt32LittleEndian(blk[4..8]) != MagicStart1 ||
                BinaryPrimitives.ReadUInt32LittleEndian(blk[8..12]) != FlagFamilyIdPresent ||
                BinaryPrimitives.ReadUInt32LittleEndian(blk[12..16]) != (0x10000000u + (uint)(i * PageSize)) ||
                BinaryPrimitives.ReadUInt32LittleEndian(blk[16..20]) != PageSize ||
                BinaryPrimitives.ReadUInt32LittleEndian(blk[20..24]) != (uint)i ||
                BinaryPrimitives.ReadUInt32LittleEndian(blk[24..28]) != 2u ||
                BinaryPrimitives.ReadUInt32LittleEndian(blk[28..32]) != 0xE48BFF59u ||
                BinaryPrimitives.ReadUInt32LittleEndian(blk[508..512]) != MagicEnd)
            {
                throw new InvalidOperationException($"UF2 data block {i} header validation failed.");
            }
        }

        for (int i = 0; i < sample.Length; i++)
        {
            int blkIndex = 1 + (i / PageSize);
            int offset = 32 + (i % PageSize);
            if (uf2[blkIndex * BlockSize + offset] != sample[i])
                throw new InvalidOperationException($"UF2 payload mismatch at byte {i}.");
        }
        // Trailing bytes in final block must be zero-padded.
        if (uf2[2 * BlockSize + 32 + 44] != 0 || uf2[2 * BlockSize + 32 + PageSize - 1] != 0)
            throw new InvalidOperationException("UF2 final block padding is non-zero.");

        Console.WriteLine("PASS: UF2 builder RP2350-E10 prefix, headers, and payload round-trip.");
    }

    private static string Required(Dictionary<string, string> options, string name) =>
        options.TryGetValue(name, out var value) && !string.IsNullOrWhiteSpace(value)
            ? value : throw new ArgumentException($"Missing --{name}.");

    private static uint ParseUInt32(string text)
    {
        if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
            return uint.Parse(text[2..], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
        return uint.Parse(text, NumberStyles.Integer, CultureInfo.InvariantCulture);
    }
}
