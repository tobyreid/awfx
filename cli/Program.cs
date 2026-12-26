// awfx - AlienFX lighting control for the Alienware AW3418DW monitor,
// without Alienware Command Center or Dell's AlienFX driver.
//
// The monitor's built-in USB hub exposes a Microchip "Hub Controller" HID device
// (VID 0424, PID 274A) that bridges USB to an I2C bus inside the monitor. The
// lighting controller is an I2C device at address 0x48 on that bus.
//
// Bridge HID reports (65 bytes, padded with FF), taken from Dell's USBtoI2C_PID274A.dll:
//   write: 00 92 <addr> <len> 00 <data...>
//   read:  00 93 <addr> <len, 4 bytes LE>      -> reply 00 94 <addr> <len> 00 <data...>
//
// Lighting commands (I2C data), taken from Dell's AlienFX64_VID_0424&PID_274A.dll:
//   04 <zones> R G B                     steady colour
//   02 <zones> R G B <tempo>             pulse                (Dell uses tempo 1E)
//   01 <zones> R G B R2 G2 B2 <tempo> 64 morph between two    (Dell uses tempo 1E)
//   F2                                   then read 15 bytes: model name (F1: 8 status bytes)
// <zones> is a bit mask, one bit per light. Brightness is applied by scaling RGB.

using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

return Cli.Run(args);

static class Cli
{
    const string Usage = """
        awfx - Alienware AW3418DW monitor lighting

          awfx info                               find the lighting controller and read its model name
          awfx color <colour> [options]           steady colour
          awfx pulse <colour> [options]           pulsing colour
          awfx morph <colour> <colour> [options]  fade between two colours
          awfx off [--zones ...]                  lights off
          awfx serve                              stay running and take the commands above, one per
                                                  line, from the named pipe \\.\pipe\awfx (used by
                                                  the PAYDAY 2 mod)
          awfx raw <hex bytes>                    send raw bytes to the lighting controller
          awfx read <register> <length>           read a controller register (F1, F2, F3)

        Options:
          --zones all|logo,front,power  which lights (default all). logo = rear Alienware logo
                                (zone 1), front = lower front light (zone 3), power = power
                                button (zone 4). Numbers 1-4 also work; 2 is probably the stand.
          --brightness 0-100    default 100
          --tempo 0-255         morph step time, about 16 ms per unit; default 30, as Dell's
                                driver sends. Has no visible effect on pulse.
          --verbose             print the HID reports

        Colours: rrggbb hex (e.g. 00c8ff) or red, green, blue, cyan, magenta, yellow, white, orange, purple.
        """;

    public static int Run(string[] args)
    {
        if (args.Length == 0 || args[0] is "-h" or "--help" or "help") { Console.WriteLine(Usage); return 0; }
        if (args[0] == "serve") return Server.Run();
        try
        {
            var o = new Options(args);
            using var dev = Bridge.Open(o.Verbose);
            if (dev is null)
            {
                Console.Error.WriteLine("Lighting controller not found (HID VID_0424 PID_274A). " +
                                        "Check the monitor's USB upstream cable is connected to this PC.");
                return 2;
            }
            switch (o.Command)
            {
                case "info":
                {
                    Console.WriteLine($"Bridge: {dev.Path}");
                    dev.WriteI2C(Lights.Address, new byte[] { 0xF2 });
                    Thread.Sleep(20);
                    var name = dev.ReadI2C(Lights.Address, 15);
                    bool ok = name is not null && name.Any(b => b != 0xFF);
                    Console.WriteLine(ok
                        ? $"Lighting controller at I2C 0x{Lights.Address:X2} reports model '{Encoding.ASCII.GetString(name!.TakeWhile(x => x is >= 32 and < 127).ToArray())}'"
                        : $"No answer from the lighting controller at I2C 0x{Lights.Address:X2}.");
                    return ok ? 0 : 3;
                }
                case "color": case "colour":
                    dev.WriteI2C(Lights.Address, Lights.Color(o.Mask, o.Colour(0), o.Brightness)); break;
                case "pulse":
                    dev.WriteI2C(Lights.Address, Lights.Pulse(o.Mask, o.Colour(0), o.Brightness, o.Tempo)); break;
                case "morph":
                    dev.WriteI2C(Lights.Address, Lights.Morph(o.Mask, o.Colour(0), o.Colour(1), o.Brightness, o.Tempo)); break;
                case "off":
                    dev.WriteI2C(Lights.Address, Lights.Color(o.Mask, (0, 0, 0), 0)); break;
                case "raw":
                    dev.WriteI2C(Lights.Address, Convert.FromHexString(string.Concat(o.Positional))); break;
                case "read":
                {
                    // awfx read <register hex> <length>: select a register, then read it back
                    dev.WriteI2C(Lights.Address, new[] { Convert.ToByte(o.Positional[0], 16) });
                    Thread.Sleep(20);
                    var r = dev.ReadI2C(Lights.Address, int.Parse(o.Positional[1]));
                    Console.WriteLine(r is null ? "no reply" : Convert.ToHexString(r) + "  '" + new string(r.Select(x => x is >= 32 and < 127 ? (char)x : '.').ToArray()) + "'");
                    return 0;
                }
                default:
                    Console.Error.WriteLine($"Unknown command '{o.Command}'.\n\n{Usage}"); return 1;
            }
            Console.WriteLine("Sent.");
            return 0;
        }
        catch (Exception e) when (e is ArgumentException or FormatException) { Console.Error.WriteLine(e.Message); return 1; }
        catch (IOException e) { Console.Error.WriteLine($"Device I/O failed: {e.Message}"); return 3; }
    }
}

/// <summary>
/// Named-pipe server so programs that can only do plain file I/O (game mod scripts) can drive
/// the lights: open \\.\pipe\awfx, write command lines such as "color ff0000 --zones front".
/// </summary>
static class Server
{
    public const string PipeName = "awfx";

    public static int Run()
    {
        using var single = new Mutex(true, @"Local\awfx-serve", out bool first);
        if (!first) { Console.Error.WriteLine("awfx serve is already running."); return 1; }
        Console.WriteLine($@"Listening on \\.\pipe\{PipeName}. Ctrl+C to stop.");
        while (true)
        {
            using var pipe = new System.IO.Pipes.NamedPipeServerStream(PipeName, System.IO.Pipes.PipeDirection.InOut, 1,
                System.IO.Pipes.PipeTransmissionMode.Byte, System.IO.Pipes.PipeOptions.None);
            pipe.WaitForConnection();
            try
            {
                using var reader = new StreamReader(pipe, Encoding.ASCII);
                string? line;
                while ((line = reader.ReadLine()) is not null)
                {
                    var args = line.Split(' ', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
                    if (args.Length == 0 || args[0] == "serve") continue;
                    Console.Write($"{DateTime.Now:HH:mm:ss} {line} -> ");
                    Cli.Run(args);
                }
            }
            catch (IOException) { /* client went away mid-line */ }
        }
    }
}

sealed class Options
{
    public string Command { get; }
    public List<string> Positional { get; } = new();
    public byte Mask { get; } = 0x0F;
    public byte Brightness { get; } = 100;
    public byte Tempo { get; } = 0x1E;
    public bool Verbose { get; }

    static readonly Dictionary<string, (byte, byte, byte)> Named = new(StringComparer.OrdinalIgnoreCase)
    {
        ["red"] = (255, 0, 0), ["green"] = (0, 255, 0), ["blue"] = (0, 0, 255), ["cyan"] = (0, 255, 255),
        ["magenta"] = (255, 0, 255), ["yellow"] = (255, 255, 0), ["white"] = (255, 255, 255),
        ["orange"] = (255, 96, 0), ["purple"] = (128, 0, 255), ["black"] = (0, 0, 0),
    };

    public Options(string[] args)
    {
        Command = args[0].ToLowerInvariant();
        for (int i = 1; i < args.Length; i++)
        {
            string a = args[i];
            string Next() => ++i < args.Length ? args[i] : throw new ArgumentException($"{a} needs a value.");
            switch (a)
            {
                case "--zones": Mask = ParseZones(Next()); break;
                case "--brightness": Brightness = Range(Next(), 100, a); break;
                case "--tempo": Tempo = Range(Next(), 255, a); break;
                case "--verbose": case "-v": Verbose = true; break;
                default:
                    if (a.StartsWith("--")) throw new ArgumentException($"Unknown option {a}.");
                    Positional.Add(a); break;
            }
        }
    }

    public (byte r, byte g, byte b) Colour(int n)
    {
        if (n >= Positional.Count) throw new ArgumentException($"'{Command}' needs {n + 1} colour(s).");
        string s = Positional[n].TrimStart('#');
        if (Named.TryGetValue(s, out var c)) return c;
        if (s.Length == 6 && uint.TryParse(s, NumberStyles.HexNumber, null, out uint v))
            return ((byte)(v >> 16), (byte)(v >> 8), (byte)v);
        throw new ArgumentException($"'{Positional[n]}' is not a colour. Use rrggbb or a name.");
    }

    static byte Range(string s, int max, string name) =>
        int.TryParse(s, out int v) && v >= 0 && v <= max ? (byte)v : throw new ArgumentException($"{name} must be 0-{max}.");

    static byte ParseZones(string s)
    {
        if (s.Equals("all", StringComparison.OrdinalIgnoreCase)) return 0x0F;
        byte m = 0;
        foreach (var part in s.Split(',', StringSplitOptions.RemoveEmptyEntries))
        {
            // Zone numbers as found on this AW3418DW: 1 = rear logo, 3 = lower front light,
            // 4 = power button. 2 lights nothing with the monitor on an arm (probably the stand).
            int z = part.Trim().ToLowerInvariant() switch
            {
                "logo" => 1,
                "front" => 3,
                "power" => 4,
                var n when int.TryParse(n, out int v) && v is >= 1 and <= 8 => v,
                _ => throw new ArgumentException("--zones takes 'all' or a list of logo, front, power or numbers 1-4, e.g. logo,front."),
            };
            m |= (byte)(1 << (z - 1));
        }
        return m;
    }
}

/// <summary>Lighting controller commands.</summary>
static class Lights
{
    public const byte Address = 0x48;

    static byte Scale(byte v, byte bright) => (byte)(v * bright / 100);

    public static byte[] Color(byte mask, (byte r, byte g, byte b) c, byte bright) =>
        new byte[] { 0x04, mask, Scale(c.r, bright), Scale(c.g, bright), Scale(c.b, bright) };

    public static byte[] Pulse(byte mask, (byte r, byte g, byte b) c, byte bright, byte tempo) =>
        new byte[] { 0x02, mask, Scale(c.r, bright), Scale(c.g, bright), Scale(c.b, bright), tempo };

    public static byte[] Morph(byte mask, (byte r, byte g, byte b) a, (byte r, byte g, byte b) b, byte bright, byte tempo) =>
        new byte[]
        {
            0x01, mask,
            Scale(a.r, bright), Scale(a.g, bright), Scale(a.b, bright),
            Scale(b.r, bright), Scale(b.g, bright), Scale(b.b, bright),
            tempo, 0x64, 0xFF, 0xFF,
        };
}

/// <summary>The hub's USB-to-I2C bridge.</summary>
sealed class Bridge : IDisposable
{
    readonly FileStream _fs;
    readonly bool _verbose;
    readonly int _outLen, _inLen;
    public string Path { get; }

    Bridge(SafeFileHandle h, string path, int outLen, int inLen, bool verbose)
    {
        _fs = new FileStream(h, FileAccess.ReadWrite, 0, isAsync: true);
        Path = path; _outLen = outLen; _inLen = inLen; _verbose = verbose;
    }

    public static Bridge? Open(bool verbose)
    {
        Native.HidD_GetHidGuid(out Guid hid);
        foreach (string path in Native.InterfacePaths(hid))
        {
            if (!path.Contains("vid_0424&pid_274a", StringComparison.OrdinalIgnoreCase)) continue;
            var h = Native.CreateFile(path, 0xC0000000, 3, IntPtr.Zero, 3, 0x40000000 /* FILE_FLAG_OVERLAPPED */, IntPtr.Zero);
            if (h.IsInvalid) { if (verbose) Console.WriteLine($"skip {path}: open failed {Marshal.GetLastWin32Error()}"); continue; }
            if (Native.HidD_GetPreparsedData(h, out IntPtr pp))
            {
                Native.HidP_GetCaps(pp, out var caps);
                Native.HidD_FreePreparsedData(pp);
                if (caps.OutputReportByteLength == 65)
                    return new Bridge(h, path, caps.OutputReportByteLength, caps.InputReportByteLength, verbose);
            }
            h.Dispose();
        }
        return null;
    }

    public void WriteI2C(byte addr, byte[] data)
    {
        if (data.Length is 0 or > 60) throw new ArgumentException("I2C data must be 1-60 bytes.");
        var head = new byte[5 + data.Length];
        head[1] = 0x92; head[2] = addr; head[3] = (byte)data.Length; head[4] = 0x00;
        data.CopyTo(head, 5);
        Thread.Sleep(10); // Dell's driver waits 10 ms before every write
        Send(head);
    }

    /// <summary>Reads <paramref name="len"/> bytes from an I2C address; null on timeout.</summary>
    public byte[]? ReadI2C(byte addr, int len)
    {
        if (len is < 1 or > 60) throw new ArgumentException("I2C read length must be 1-60.");
        Send(new byte[] { 0x00, 0x93, addr, (byte)len, 0x00, 0x00, 0x00 });
        var buf = new byte[_inLen];
        using var cts = new CancellationTokenSource(1000);
        try
        {
            int n = _fs.ReadAsync(buf, 0, buf.Length, cts.Token).GetAwaiter().GetResult();
            if (_verbose) Console.WriteLine("< " + Convert.ToHexString(buf, 0, Math.Min(n, 24)) + "...");
            return n >= 5 + len && buf[1] == 0x94 ? buf[5..(5 + len)] : null;
        }
        catch (OperationCanceledException) { return null; }
    }

    void Send(byte[] head)
    {
        var report = new byte[_outLen];
        Array.Fill(report, (byte)0xFF);
        head.CopyTo(report, 0);
        if (_verbose) Console.WriteLine("> " + Convert.ToHexString(report, 0, 24) + "...");
        if (!_fs.WriteAsync(report, 0, report.Length).Wait(2000)) throw new IOException("write timed out");
    }

    public void Dispose() => _fs.Dispose();
}

static class Native
{
    [StructLayout(LayoutKind.Sequential)]
    public unsafe struct HIDP_CAPS
    {
        public ushort Usage, UsagePage, InputReportByteLength, OutputReportByteLength, FeatureReportByteLength;
        public fixed ushort Reserved[17];
        public fixed ushort Counts[10];
    }

    [DllImport("hid.dll")] public static extern void HidD_GetHidGuid(out Guid guid);
    [DllImport("hid.dll", SetLastError = true)] public static extern bool HidD_GetPreparsedData(SafeFileHandle h, out IntPtr data);
    [DllImport("hid.dll")] public static extern bool HidD_FreePreparsedData(IntPtr data);
    [DllImport("hid.dll")] public static extern int HidP_GetCaps(IntPtr data, out HIDP_CAPS caps);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr sa, uint disposition, uint flags, IntPtr template);

    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
    static extern int CM_Get_Device_Interface_List_Size(out int len, ref Guid guid, string? deviceId, int flags);
    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
    static extern int CM_Get_Device_Interface_List(ref Guid guid, string? deviceId, [Out] char[] buf, int len, int flags);

    public static string[] InterfacePaths(Guid guid)
    {
        if (CM_Get_Device_Interface_List_Size(out int len, ref guid, null, 0) != 0 || len <= 1) return Array.Empty<string>();
        var buf = new char[len];
        if (CM_Get_Device_Interface_List(ref guid, null, buf, len, 0) != 0) return Array.Empty<string>();
        return new string(buf).Split('\0', StringSplitOptions.RemoveEmptyEntries);
    }
}
