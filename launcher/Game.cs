// Finding the game, the patched host exe, starting the bot host and the client
// (port of patch_host.py, start_host.ps1, inject_ue4ss.ps1, start_client.ps1).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using Microsoft.Win32;

namespace QLLocal
{
    public class Game
    {
        public const string AppId = "651150";
        public const string ClientExeName = "TimeWatch-Win64-Shipping";
        public const string HostExeName = "TimeWatchHost-Win64-Shipping";

        readonly string root;
        readonly Action<string> log;
        public string GameDir;        // ...\steamapps\common\TimeWatch
        public string BinDir;         // GameDir\TimeWatch\Binaries\Win64
        public string HostUserDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "TimeWatchHost");

        public Game(string root, Action<string> log) { this.root = root; this.log = log; }

        // ---------------------------------------------------------------- Steam / game
        public static string SteamPath()
        {
            using (var k = Registry.CurrentUser.OpenSubKey(@"Software\Valve\Steam"))
            {
                var p = k == null ? null : k.GetValue("SteamPath") as string;
                return p == null ? null : p.Replace('/', '\\');
            }
        }

        // All Steam library folders; the game can be in any of them.
        static List<string> Libraries(string steam)
        {
            var libs = new List<string> { steam };
            var vdf = Path.Combine(steam, @"steamapps\libraryfolders.vdf");
            if (File.Exists(vdf))
                foreach (Match m in Regex.Matches(File.ReadAllText(vdf), "\"path\"\\s+\"([^\"]+)\""))
                    libs.Add(m.Groups[1].Value.Replace(@"\\", @"\"));
            return libs;
        }

        public bool FindGame(string overrideDir)
        {
            var cands = new List<string>();
            if (!string.IsNullOrEmpty(overrideDir)) cands.Add(overrideDir);
            var steam = SteamPath();
            if (steam != null)
                foreach (var lib in Libraries(steam))
                {
                    var acf = Path.Combine(lib, @"steamapps\appmanifest_" + AppId + ".acf");
                    string dir = "TimeWatch";
                    if (File.Exists(acf))
                    {
                        var m = Regex.Match(File.ReadAllText(acf), "\"installdir\"\\s+\"([^\"]+)\"");
                        if (m.Success) dir = m.Groups[1].Value;
                    }
                    cands.Add(Path.Combine(lib, @"steamapps\common", dir));
                }
            foreach (var c in cands)
                if (File.Exists(Path.Combine(c, @"TimeWatch\Binaries\Win64\" + ClientExeName + ".exe")))
                {
                    GameDir = c;
                    BinDir = Path.Combine(c, @"TimeWatch\Binaries\Win64");
                    return true;
                }
            return false;
        }

        public static bool SteamRunning() { return Process.GetProcessesByName("steam").Length > 0; }

        // ---------------------------------------------------------------- host exe
        // A host-only copy of the game exe; the original (your client, under EasyAntiCheat)
        // is never modified. File offsets of the patches (see patch_host.py).
        static readonly string[][] Patches =
        {
            // AServerLobbyGameMode::BeginPlay: no TryStartMatch with an empty descriptor
            new[] { "7571F6", "e8d5aa0300", "9090909090" },
            // ControllerEnteredLobby: the server-build-only gate -> true
            new[] { "75BE6C", "e87f00b7ff", "b001909090" },
            // ...required players -> ConnectionCount >= 2
            new[] { "75BE79", "488bcbe8bf13010084c00f840d010000", "83bbc8020000020f8c10010000909090" },
            // ...then StartQuickMatch
            new[] { "75BF8C", "488bcbe8dc21fbff", "488bcbe83c000300" },
        };

        static byte[] Hex(string s)
        {
            var b = new byte[s.Length / 2];
            for (int i = 0; i < b.Length; i++) b[i] = Convert.ToByte(s.Substring(i * 2, 2), 16);
            return b;
        }

        static bool At(byte[] data, int off, byte[] want)
        {
            if (off + want.Length > data.Length) return false;
            for (int i = 0; i < want.Length; i++) if (data[off + i] != want[i]) return false;
            return true;
        }

        public void EnsureHostExe()
        {
            var src = Path.Combine(BinDir, ClientExeName + ".exe");
            var dst = Path.Combine(BinDir, HostExeName + ".exe");
            if (File.Exists(dst) && File.GetLastWriteTimeUtc(dst) >= File.GetLastWriteTimeUtc(src))
            {
                var cur = File.ReadAllBytes(dst);
                bool ok = true;
                foreach (var p in Patches) ok &= At(cur, Convert.ToInt32(p[0], 16), Hex(p[2]));
                if (ok) { log(Lang.T("The server exe is ready.", "Exe хоста уже готов.")); return; }
            }
            log(Lang.T("Creating the server exe (a copy of the game with 4 patches)...", "Создаю exe хоста (копия игры с 4 патчами)..."));
            var data = File.ReadAllBytes(src);
            foreach (var p in Patches)
            {
                int off = Convert.ToInt32(p[0], 16);
                if (!At(data, off, Hex(p[1])))
                    throw new Exception(Lang.T("unexpected game version (bytes at offset 0x", "версия игры не совпадает с ожидаемой (байты по смещению 0x") + p[0] + ")");
                var n = Hex(p[2]);
                Array.Copy(n, 0, data, off, n.Length);
            }
            try { File.WriteAllBytes(dst, data); }
            catch (UnauthorizedAccessException)
            {
                throw new Exception(Lang.T("no write access to the game folder:\n", "нет прав на запись в папку игры:\n") + BinDir +
                                    Lang.T("\nRun the launcher once as administrator.", "\nЗапустите лаунчер один раз от имени администратора."));
            }
            log(Lang.T("The server exe was created.", "Exe хоста создан."));
        }

        // ---------------------------------------------------------------- host config
        public void WriteHostConfig(bool nullSubsystem = false)
        {
            var cfg = Path.Combine(HostUserDir, @"Saved\Config\WindowsNoEditor");
            Directory.CreateDirectory(cfg);
            // start on the server lobby as a listen server; Steam on its own query port (the
            // client binds 27015); higher net rates (the stock 30 KB/s makes replication crawl)
            string online = nullSubsystem
                ? "[OnlineSubsystem]\r\nDefaultPlatformService=Null\r\n\r\n" +
                  "[/Script/Engine.Engine]\r\n!NetDriverDefinitions=ClearArray\r\n" +
                  "+NetDriverDefinitions=(DefName=\"GameNetDriver\",DriverClassName=\"OnlineSubsystemUtils.IpNetDriver\",DriverClassNameFallback=\"OnlineSubsystemUtils.IpNetDriver\")\r\n" +
                  "+NetDriverDefinitions=(DefName=\"DemoNetDriver\",DriverClassName=\"/Script/Engine.DemoNetDriver\",DriverClassNameFallback=\"/Script/Engine.DemoNetDriver\")\r\n\r\n" +
                  "[/Script/Engine.GameEngine]\r\n!NetDriverDefinitions=ClearArray\r\n" +
                  "+NetDriverDefinitions=(DefName=\"GameNetDriver\",DriverClassName=\"OnlineSubsystemUtils.IpNetDriver\",DriverClassNameFallback=\"OnlineSubsystemUtils.IpNetDriver\")\r\n" +
                  "+NetDriverDefinitions=(DefName=\"DemoNetDriver\",DriverClassName=\"/Script/Engine.DemoNetDriver\",DriverClassNameFallback=\"/Script/Engine.DemoNetDriver\")\r\n\r\n" +
                  "[OnlineSubsystemSteam]\r\nbEnabled=false\r\n\r\n"
                : "[OnlineSubsystemSteam]\r\nGameServerQueryPort=27016\r\n\r\n";
            File.WriteAllText(Path.Combine(cfg, "Engine.ini"),
                "[/Script/EngineSettings.GameMapsSettings]\r\n" +
                "GameDefaultMap=/Game/MainMenu/ServerLobby.ServerLobby\r\n" +
                "LocalMapOptions=?listen\r\n\r\n" + online +
                "[/Script/OnlineSubsystemUtils.IpNetDriver]\r\nMaxClientRate=1000000\r\nMaxInternetClientRate=1000000\r\n\r\n" +
                "[/Script/Engine.Player]\r\nConfiguredInternetSpeed=1000000\r\nConfiguredLanSpeed=1000000\r\n",
                Encoding.ASCII);
        }

        // ---------------------------------------------------------------- injection
        [DllImport("kernel32", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
        [DllImport("kernel32", SetLastError = true)] static extern IntPtr VirtualAllocEx(IntPtr h, IntPtr addr, UIntPtr size, uint type, uint protect);
        [DllImport("kernel32", SetLastError = true)] static extern bool WriteProcessMemory(IntPtr h, IntPtr addr, byte[] buf, UIntPtr size, out UIntPtr written);
        [DllImport("kernel32", SetLastError = true)] static extern IntPtr CreateRemoteThread(IntPtr h, IntPtr attr, UIntPtr stack, IntPtr start, IntPtr param, uint flags, IntPtr id);
        [DllImport("kernel32", CharSet = CharSet.Ansi)] static extern IntPtr GetProcAddress(IntPtr mod, string name);
        [DllImport("kernel32", CharSet = CharSet.Unicode)] static extern IntPtr GetModuleHandle(string name);
        [DllImport("kernel32")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
        [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
        [DllImport("user32")] static extern bool ShowWindow(IntPtr h, int cmd);
        [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hWnd);
        [DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint count, INPUT[] inputs, int size);
        [StructLayout(LayoutKind.Sequential)] struct KEYBDINPUT
        {
            public ushort wVk, wScan;
            public uint dwFlags, time;
            public IntPtr dwExtraInfo;
        }
        [StructLayout(LayoutKind.Explicit)] struct INPUTUNION { [FieldOffset(0)] public KEYBDINPUT ki; }
        [StructLayout(LayoutKind.Sequential)] struct INPUT { public uint type; public INPUTUNION U; }
        const uint INPUT_KEYBOARD = 1, KEYEVENTF_KEYUP = 2, KEYEVENTF_UNICODE = 4;

        static void Key(ushort vk)
        {
            var pair = new INPUT[2];
            pair[0].type = pair[1].type = INPUT_KEYBOARD;
            pair[0].U.ki.wVk = pair[1].U.ki.wVk = vk;
            pair[1].U.ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, pair, Marshal.SizeOf(typeof(INPUT)));
        }

        static void TypeConsoleText(string value)
        {
            foreach (char c in value)
            {
                var pair = new INPUT[2];
                pair[0].type = pair[1].type = INPUT_KEYBOARD;
                pair[0].U.ki.wScan = pair[1].U.ki.wScan = c;
                pair[0].U.ki.dwFlags = KEYEVENTF_UNICODE;
                pair[1].U.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                SendInput(2, pair, Marshal.SizeOf(typeof(INPUT)));
            }
        }

        void JoinThroughGameConsole(string host, string userDir)
        {
            string gameLog = Path.Combine(userDir, "TimeWatch.log");
            log(Lang.T("Waiting for the main menu before enabling the Unreal console...", "Esperando el menú principal para activar la consola de Unreal..."));
            Process client = null;
            DateTime deadline = DateTime.Now.AddSeconds(90);
            while (DateTime.Now < deadline)
            {
                foreach (var p in Process.GetProcessesByName(ClientExeName))
                {
                    try { p.Refresh(); if (!p.HasExited && p.MainWindowHandle != IntPtr.Zero) { client = p; break; } }
                    catch { }
                }
                if (client != null && LogHas(gameLog, "Browse: /Game/MainMenu/MainMenu")) break;
                Thread.Sleep(500);
            }
            if (client == null || client.HasExited || !LogHas(gameLog, "Browse: /Game/MainMenu/MainMenu"))
                throw new Exception(Lang.T("The game did not reach its main menu; check TimeWatch.log.", "El juego no llegó al menú principal; revisa TimeWatch.log."));

            log(Lang.T("Loading the enabled UE4SS console mod...", "Cargando el mod de consola UE4SS habilitado..."));
            Inject(client.Id, Path.Combine(root, @"ue4ss\UE4SS.dll"));
            Thread.Sleep(2500);
            client.Refresh();
            if (client.HasExited) throw new Exception(Lang.T("The game closed while the console mod was loading (possibly rejected by EAC). EAC was not disabled.", "El juego se cerró al cargar el mod de consola (posiblemente rechazado por EAC). EAC no se desactivó."));
            ShowWindow(client.MainWindowHandle, 9);
            SetForegroundWindow(client.MainWindowHandle);
            Thread.Sleep(700);
            Key(0x79);                         // F10: ConsoleEnablerMod's layout-independent console key
            Thread.Sleep(400);
            TypeConsoleText("open " + host + ":7777");
            Key(0x0D);                         // Enter
            log(Lang.T("Sent `open " + host + ":7777` through the game console. Check TimeWatch.log for the travel result.", "Se envió `open " + host + ":7777` por la consola. Revisa TimeWatch.log para ver el resultado."));
        }

        static void Inject(int pid, string dll)
        {
            IntPtr h = OpenProcess(0x1F0FFF, false, pid);
            if (h == IntPtr.Zero) throw new Exception("OpenProcess: error " + Marshal.GetLastWin32Error());
            try
            {
                byte[] path = Encoding.Unicode.GetBytes(dll + "\0");
                IntPtr mem = VirtualAllocEx(h, IntPtr.Zero, (UIntPtr)path.Length, 0x3000, 0x04);
                UIntPtr w;
                WriteProcessMemory(h, mem, path, (UIntPtr)path.Length, out w);
                IntPtr ll = GetProcAddress(GetModuleHandle("kernel32.dll"), "LoadLibraryW");
                IntPtr t = CreateRemoteThread(h, IntPtr.Zero, UIntPtr.Zero, ll, mem, 0, IntPtr.Zero);
                if (t == IntPtr.Zero) throw new Exception("CreateRemoteThread: error " + Marshal.GetLastWin32Error());
                WaitForSingleObject(t, 15000);
                CloseHandle(t);
            }
            finally { CloseHandle(h); }
        }

        // ---------------------------------------------------------------- host
        public static void KillHosts()
        {
            foreach (var p in Process.GetProcessesByName(HostExeName))
                try { p.Kill(); p.WaitForExit(5000); } catch { }
        }

        string HostLog { get { return Path.Combine(HostUserDir, "host.log"); } }

        static bool LogHas(string file, string what)
        {
            try
            {
                using (var fs = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                using (var r = new StreamReader(fs))
                    return r.ReadToEnd().Contains(what);
            }
            catch { return false; }
        }

        Process StartHostOnce(int backendPort, bool bots, bool interactive, bool nullSubsystem, Func<bool> cancelled)
        {
            foreach (var f in new[] { HostLog, Path.Combine(HostUserDir, "qlhost.log") })
                try { if (File.Exists(f)) File.Delete(f); } catch { }
            var psi = new ProcessStartInfo(Path.Combine(BinDir, HostExeName + ".exe"))
            {
                Arguments = "-UserDir=" + Quote(HostUserDir + "\\") + " -BackendURL=http://127.0.0.1:" + backendPort +
                            " -windowed -ResX=800 -ResY=450 -abslog=" + Quote(HostLog) + " -unattended",
                WorkingDirectory = BinDir,
                UseShellExecute = false,
            };
            // Standard local mode sets the Steam app id; experimental LAN host mode uses Null/IP.
            if (!nullSubsystem)
            {
                psi.EnvironmentVariables["SteamAppId"] = AppId;
                psi.EnvironmentVariables["SteamGameId"] = AppId;
            }
            if (interactive) psi.EnvironmentVariables["QLLOCAL_INTERACTIVE_HOST"] = "1";
            var p = Process.Start(psi);
            // qlhost.dll right away: silences the EAC message box, hides the window, mutes the
            // audio, patches the lobby / match flow
            Thread.Sleep(500);
            Inject(p.Id, Path.Combine(root, @"qlhost\qlhost.dll"));
            var deadline = DateTime.Now.AddSeconds(90);
            while (DateTime.Now < deadline && !p.HasExited && !cancelled())
            {
                if (LogHas(HostLog, "LoadMap(")) break;
                Thread.Sleep(500);
            }
            if (p.HasExited || cancelled()) return null;
            // minimized without activation: it never steals focus (or the mouse) from the client
            for (int i = 0; i < 20 && p.MainWindowHandle == IntPtr.Zero; i++) { Thread.Sleep(250); p.Refresh(); }
            if (p.MainWindowHandle != IntPtr.Zero) ShowWindow(p.MainWindowHandle, interactive ? 1 : 7);
            if (bots)
            {
                Thread.Sleep(3000);
                if (p.HasExited) return null;
                Inject(p.Id, Path.Combine(root, @"ue4ss\UE4SS.dll"));
            }
            // the host has occasionally died in its first seconds: make sure it survives them
            for (int i = 0; i < 15 && !p.HasExited && !cancelled(); i++) Thread.Sleep(1000);
            return p.HasExited ? null : p;
        }

        public Process StartHost(int backendPort, bool bots, bool interactive, bool nullSubsystem, Func<bool> cancelled)
        {
            KillHosts();
            Directory.CreateDirectory(HostUserDir);
            foreach (var f in new[] { HostLog, Path.Combine(HostUserDir, "qlhost.log"), Path.Combine(root, @"ue4ss\UE4SS.log") })
                try { if (File.Exists(f)) File.Copy(f, Regex.Replace(f, @"\.log$", "-prev.log"), true); } catch { }
            for (int attempt = 1; attempt <= 3 && !cancelled(); attempt++)
            {
                log(attempt == 1 ? Lang.T(interactive ? "Starting the playable LAN host (up to 30 s)..." : bots ? "Starting the server with bots (up to 30 s)..." : "Starting the local server (up to 30 s)...",
                                                  interactive ? "Запускаю игровой LAN-хост (до 30 с)..." : bots ? "Запускаю сервер с ботами (до 30 с)..." : "Запускаю локальный сервер (до 30 с)...")
                                 : Lang.T("The server crashed while starting, attempt ", "Сервер упал при старте, попытка ") + attempt + "...");
                var p = StartHostOnce(backendPort, bots, interactive, nullSubsystem, cancelled);
                if (p != null) return p;
                KillHosts();
            }
            return null;
        }

        // ---------------------------------------------------------------- client
        public void StartClient(int backendPort, bool nullSubsystem = false, string localUserName = null, string directHost = null)
        {
            string userDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "QLLocalSteamlessTest");
            Directory.CreateDirectory(userDir);
            string clientLog = Path.Combine(userDir, "TimeWatch.log");
            try { if (File.Exists(clientLog)) File.Copy(clientLog, Path.Combine(userDir, "TimeWatch-prev.log"), true); } catch { }
            if (nullSubsystem)
            {
                string cfg = Path.Combine(userDir, @"Saved\Config\WindowsNoEditor");
                Directory.CreateDirectory(cfg);
                File.WriteAllText(Path.Combine(cfg, "Engine.ini"),
                    "[OnlineSubsystem]\r\nDefaultPlatformService=Null\r\n\r\n" +
                    "[OnlineSubsystemNull]\r\nbAutoLoginAtStartup=true\r\nbRequireLoginCredentials=true\r\nbOnlineRequiresSecondLogin=false\r\nbForceStableNullId=true\r\n\r\n" +
                    "[/Script/Engine.Engine]\r\n!NetDriverDefinitions=ClearArray\r\n" +
                    "+NetDriverDefinitions=(DefName=\"GameNetDriver\",DriverClassName=\"OnlineSubsystemUtils.IpNetDriver\",DriverClassNameFallback=\"OnlineSubsystemUtils.IpNetDriver\")\r\n" +
                    "+NetDriverDefinitions=(DefName=\"DemoNetDriver\",DriverClassName=\"/Script/Engine.DemoNetDriver\",DriverClassNameFallback=\"/Script/Engine.DemoNetDriver\")\r\n\r\n" +
                    "[/Script/Engine.GameEngine]\r\n!NetDriverDefinitions=ClearArray\r\n" +
                    "+NetDriverDefinitions=(DefName=\"GameNetDriver\",DriverClassName=\"OnlineSubsystemUtils.IpNetDriver\",DriverClassNameFallback=\"OnlineSubsystemUtils.IpNetDriver\")\r\n" +
                    "+NetDriverDefinitions=(DefName=\"DemoNetDriver\",DriverClassName=\"/Script/Engine.DemoNetDriver\",DriverClassNameFallback=\"/Script/Engine.DemoNetDriver\")\r\n\r\n" +
                    "[OnlineSubsystemSteam]\r\nbEnabled=false\r\n",
                    Encoding.ASCII);
            }
            // through the EasyAntiCheat launcher, like Steam does
            var psi = new ProcessStartInfo(Path.Combine(GameDir, "Launch_Game.exe"))
            {
                Arguments = "-BackendURL=http://127.0.0.1:" + backendPort +
                            " -abslog=" + Quote(clientLog) +
                            (nullSubsystem ? " -UserDir=" + Quote(userDir + "\\") +
                                " -AUTH_LOGIN=" + Quote(string.IsNullOrWhiteSpace(localUserName) ? "QLPlayer" : localUserName.Trim()) +
                                " -AUTH_PASSWORD=ql-local" : "") +
                            "",
                WorkingDirectory = GameDir,
                UseShellExecute = false,
            };
            if (!nullSubsystem)
            {
                psi.EnvironmentVariables["SteamAppId"] = AppId;
                psi.EnvironmentVariables["SteamGameId"] = AppId;
            }
            Process.Start(psi);
            if (!string.IsNullOrWhiteSpace(directHost)) JoinThroughGameConsole(directHost.Trim(), userDir);
        }

        public static bool ClientRunning() { return Process.GetProcessesByName(ClientExeName).Length > 0; }

        // quotes only when needed; a trailing backslash is doubled so it doesn't escape the quote
        static string Quote(string s)
        {
            if (!s.Contains(" ")) return s;
            return "\"" + (s.EndsWith("\\") ? s + "\\" : s) + "\"";
        }
    }
}
