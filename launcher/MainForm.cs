// The launcher window: language / map / rounds / bots, a Play button and a log of what it does.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace QLLocal
{
    // UI language: English (default) or Russian.
    public static class Lang
    {
        public static bool Ru;
        public static string T(string en, string ru) { return Ru ? ru : en; }
    }

    public class MainForm : Form
    {
        // display name (en | ru) | match.ini value
        static readonly string[][] Maps =
        {
            new[] { "Random map", "Случайная карта", "random" },
            new[] { "Quantum Arena (1v1)", "Quantum Arena (1v1)", "Quantum Arena" },
            new[] { "Quantum Arena Night Alt (1v1)", "Quantum Arena Night Alt (1v1)", "Quantum Arena Night Alt" },
            new[] { "Overpass (1v1)", "Overpass (1v1)", "Overpass" },
            new[] { "Overpass Domination (1v1)", "Overpass Domination (1v1)", "Overpass_Domination" },
            new[] { "Chronos (1v1)", "Chronos (1v1)", "Chronos" },
            new[] { "Container Yard (1v1 and 2v2)", "Container Yard (1v1 и 2v2)", "Container Yard" },
            new[] { "Quantum Stadium (2v2)", "Quantum Stadium (2v2)", "Quantum Stadium" },
            new[] { "Quantum Stadium Night (2v2)", "Quantum Stadium Night (2v2)", "Quantum Stadium Night" },
            new[] { "Cargo Ship (2v2)", "Cargo Ship (2v2)", "Cargo Ship" },
            new[] { "Museum Day (2v2)", "Museum Day (2v2)", "Museum Day" },
        };

        readonly string root = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
        readonly ComboBox lang = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 110 };
        readonly ComboBox mode = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 235 };
        readonly TextBox hostIp = new TextBox { Width = 170 };
        readonly ListBox rooms = new ListBox { Width = 440, Height = 58 };
        readonly Button refreshRooms = new Button { Text = "Refresh rooms", Width = 110, Height = 26 };
        readonly TextBox customName = new TextBox { Width = 235 };
        readonly ComboBox map = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 260 };
        readonly ComboBox matchType = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 170 };
        readonly NumericUpDown points = new NumericUpDown { Minimum = 1, Maximum = 5, Value = 1, Width = 60 };
        readonly CheckBox bots = new CheckBox { Checked = true, AutoSize = true };
        readonly Button play = new Button { Width = 160, Height = 36 };
        readonly TextBox logBox = new TextBox { Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical, Dock = DockStyle.Fill, BackColor = Color.White };
        readonly Label mapLabel = new Label { AutoSize = true, Anchor = AnchorStyles.Left };
        readonly Label pointsLabel = new Label { AutoSize = true, Anchor = AnchorStyles.Left };
        readonly Label langLabel = new Label { AutoSize = true, Anchor = AnchorStyles.Left, Text = "Language / Язык:" };
        readonly Label modeLabel = new Label { AutoSize = true, Anchor = AnchorStyles.Left };
        readonly Label customNameLabel = new Label { AutoSize = true, Anchor = AnchorStyles.Left };
        readonly Label hostIpLabel = new Label { AutoSize = true, Anchor = AnchorStyles.Left };
        readonly Label matchTypeLabel = new Label { AutoSize = true, Anchor = AnchorStyles.Left };
        readonly Label hint = new Label { AutoSize = true, ForeColor = Color.DimGray };
        readonly Label gameLabel = new Label { AutoSize = true, ForeColor = Color.DimGray };
        Game game;
        Backend backend;
        Thread worker;
        volatile bool cancel;
        StreamWriter logFile;
        bool loading = true;
        bool ready;
        readonly Dictionary<string, string> settings = new Dictionary<string, string>();

        public MainForm()
        {
            Width = 660; Height = 500;
            MinimumSize = new Size(560, 400);
            StartPosition = FormStartPosition.CenterScreen;
            Font = new Font("Segoe UI", 9.5f);
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }

            lang.Items.Add("English");
            lang.Items.Add("Русский");
            var top = new TableLayoutPanel { Dock = DockStyle.Top, AutoSize = true, ColumnCount = 4, Padding = new Padding(10, 10, 10, 4) };
            top.Controls.Add(langLabel, 0, 0);
            top.Controls.Add(lang, 1, 0);
            top.Controls.Add(modeLabel, 0, 1);
            top.Controls.Add(mode, 1, 1);
            top.Controls.Add(mapLabel, 0, 2);
            top.Controls.Add(map, 1, 2);
            top.Controls.Add(pointsLabel, 2, 2);
            top.Controls.Add(points, 3, 2);
            top.Controls.Add(matchTypeLabel, 0, 3);
            top.Controls.Add(matchType, 1, 3);
            top.Controls.Add(bots, 1, 4);
            top.Controls.Add(customNameLabel, 0, 5);
            top.Controls.Add(customName, 1, 5);
            top.Controls.Add(hostIpLabel, 0, 6);
            top.Controls.Add(hostIp, 1, 6);
            top.Controls.Add(rooms, 1, 7);
            top.Controls.Add(refreshRooms, 2, 7);
            top.Controls.Add(hint, 1, 8);
            top.SetColumnSpan(hint, 3);
            top.Controls.Add(gameLabel, 1, 9);
            top.SetColumnSpan(gameLabel, 3);

            var bottom = new FlowLayoutPanel { Dock = DockStyle.Bottom, Height = 52, FlowDirection = FlowDirection.RightToLeft, Padding = new Padding(10, 6, 10, 6) };
            bottom.Controls.Add(play);
            var logPanel = new Panel { Dock = DockStyle.Fill, Padding = new Padding(10, 4, 10, 4) };
            logPanel.Controls.Add(logBox);
            Controls.Add(logPanel);
            Controls.Add(bottom);
            Controls.Add(top);

            play.Click += OnPlay;
            refreshRooms.Click += (s, e) => RefreshRooms();
            rooms.SelectedIndexChanged += (s, e) =>
            {
                var selectedRoom = rooms.SelectedItem as LanRoom;
                if (selectedRoom != null) { hostIp.Text = selectedRoom.Address; if (!loading) WriteSetting("lanHost", selectedRoom.Address); }
            };
            mode.SelectedIndexChanged += (s, e) =>
            {
                if (!loading && mode.SelectedIndex >= 0) WriteSetting("mode", mode.SelectedIndex.ToString());
                UpdateModeUi();
            };
            hostIp.Leave += (s, e) => { if (!loading) WriteSetting("lanHost", hostIp.Text.Trim()); };
            customName.Leave += (s, e) =>
            {
                if (loading) return;
                customName.Text = CleanPlayerName(customName.Text);
                WriteSetting("playerName", customName.Text);
            };
            // match.ini is read by the host before every match: changes apply to the next one
            map.SelectedIndexChanged += (s, e) => OnSettingsChanged();
            points.ValueChanged += (s, e) => OnSettingsChanged();
            matchType.SelectedIndexChanged += (s, e) =>
            {
                if (loading || matchType.SelectedIndex < 0) return;
                WriteSetting("matchType", matchType.SelectedIndex.ToString());
                SaveQueueMode();
                OnSettingsChanged();
            };
            lang.SelectedIndexChanged += (s, e) =>
            {
                Lang.Ru = lang.SelectedIndex == 1;
                if (!loading) { WriteSetting("language", Lang.Ru ? "ru" : "en"); ApplyTexts(); }
            };
            FormClosing += OnClosing;
            Load += (s, e) => Init();
        }

        bool Running { get { return worker != null && worker.IsAlive; } }

        // all texts of the window in the current language
        void ApplyTexts()
        {
            Text = Lang.T("Quantum League — community play", "Quantum League — игра по сети");
            int selectedMode = Math.Max(0, mode.SelectedIndex);
            bool wasLoading = loading;
            loading = true;
            mode.Items.Clear();
            mode.Items.Add(Lang.T("Solo (bots on this PC)", "Одиночная игра (боты на этом ПК)"));
            mode.Items.Add(Lang.T("Host a LAN match", "Создать игру по локальной сети"));
            mode.Items.Add(Lang.T("Join LAN (Null/IP, experimental)", "Войти в LAN (Null/IP, эксперимент)"));
            mode.Items.Add(Lang.T("Probe without Steam (experimental)", "Проверка без Steam (эксперимент)"));
            mode.SelectedIndex = Math.Min(selectedMode, mode.Items.Count - 1);
            int selectedMatchType = Math.Max(0, matchType.SelectedIndex);
            matchType.Items.Clear();
            matchType.Items.Add(Lang.T("Casual 1v1", "Обычная 1 на 1"));
            matchType.Items.Add(Lang.T("Casual 2v2", "Обычная 2 на 2"));
            matchType.SelectedIndex = Math.Min(selectedMatchType, matchType.Items.Count - 1);
            mapLabel.Text = Lang.T("Map:", "Карта:");
            pointsLabel.Text = Lang.T("Rounds to win:", "Раундов до победы:");
            matchTypeLabel.Text = Lang.T("Match type:", "Тип матча:");
            bots.Text = Lang.T("Bots", "Боты");
            modeLabel.Text = Lang.T("Play mode:", "Режим игры:");
            customNameLabel.Text = Lang.T("Player name:", "Имя игрока:");
            hostIpLabel.Text = Lang.T("Host IPv4 address:", "IPv4-адрес хоста:");
            refreshRooms.Text = Lang.T("Refresh rooms", "Buscar salas");
            play.Text = Running ? Lang.T("Stop server", "Остановить сервер") : Lang.T("Play", "Играть");
            int sel = map.SelectedIndex;
            map.Items.Clear();
            foreach (var m in Maps) map.Items.Add(Lang.Ru ? m[1] : m[0]);
            map.SelectedIndex = Math.Max(0, sel);
            loading = wasLoading;
            if (game != null && game.GameDir != null) gameLabel.Text = Lang.T("Game: ", "Игра: ") + game.GameDir;
            UpdateModeUi();
        }

        void UpdateModeUi()
        {
            int selected = Math.Max(0, mode.SelectedIndex);
            bool joining = selected == 2;
            bool matchSettings = selected == 0 || selected == 1;
            mapLabel.Visible = map.Visible = pointsLabel.Visible = points.Visible = matchSettings;
            matchTypeLabel.Visible = matchType.Visible = selected == 1;
            bots.Visible = selected == 0;
            hostIpLabel.Visible = hostIp.Visible = joining;
            rooms.Visible = refreshRooms.Visible = joining;
            customNameLabel.Visible = customName.Visible = true;
            hint.Text = selected == 1
                    ? Lang.T("This PC hosts the selected mode/map. Give your friend this PC's LAN IPv4; Join attempts a direct connection.",
                             "Este PC aloja el modo y mapa elegidos. Comparte su IPv4; «Unirse» intentará conexión directa.")
                : joining
                    ? Lang.T("Refresh rooms to find hosts on this LAN, select one, then press Play. You can also enter its IPv4 manually.",
                             "Actualiza la lista para buscar anfitriones en esta LAN, selecciona uno y pulsa «Jugar». También puedes escribir su IPv4.")
                    : selected == 3
                        ? Lang.T("Diagnostic only: uses an isolated Unreal Null/IP profile and does not start Steam itself. The game or EAC may still require Steam.",
                                 "Solo diagnóstico: usa un perfil aislado Null/IP de Unreal y no inicia Steam por su cuenta. El juego o EAC aún podrían exigir Steam.")
                        : Lang.T("Press Play to start the local server and game. In-game: Play → casual 1v1 or 2v2.",
                                 "Pulsa «Jugar» para iniciar el servidor local y el juego. Dentro: Jugar → casual 1v1 o 2v2.");
        }

        void RefreshRooms()
        {
            refreshRooms.Enabled = false;
            rooms.Items.Clear();
            rooms.Items.Add(Lang.T("Searching this local network...", "Buscando en esta red local..."));
            var scan = new Thread(() =>
            {
                List<LanRoom> found;
                try { found = LanRoomScanner.Scan(1800); }
                catch (Exception ex) { Log(Lang.T("Room search failed: ", "Falló la búsqueda de salas: ") + ex.Message); found = new List<LanRoom>(); }
                if (IsDisposed) return;
                BeginInvoke((Action)(() =>
                {
                    rooms.Items.Clear();
                    foreach (var room in found) rooms.Items.Add(room);
                    if (found.Count == 0) rooms.Items.Add(Lang.T("No rooms found on this LAN; enter the host IP below.", "No se encontraron salas en esta LAN; puedes escribir la IP abajo."));
                    refreshRooms.Enabled = true;
                }));
            }) { IsBackground = true };
            scan.Start();
        }

        // ---------------------------------------------------------------- log
        void Log(string msg)
        {
            var line = DateTime.Now.ToString("HH:mm:ss") + "  " + msg;
            try { if (logFile != null) { logFile.WriteLine(line); logFile.Flush(); } } catch { }
            if (IsDisposed || !IsHandleCreated) return;
            BeginInvoke((Action)(() => logBox.AppendText(line.Replace("\n", "\r\n          ") + "\r\n")));
        }

        void Init()
        {
            try { logFile = new StreamWriter(Path.Combine(root, "launcher.log"), false, Encoding.UTF8); } catch { }
            LoadSettings();
            string l;
            Lang.Ru = settings.TryGetValue("language", out l) && l == "ru";
            lang.SelectedIndex = Lang.Ru ? 1 : 0;
            int savedMode;
            savedMode = settings.TryGetValue("mode", out l) && int.TryParse(l, out savedMode) ? Math.Max(0, Math.Min(3, savedMode)) : 0;
            int savedMatchType;
            savedMatchType = settings.TryGetValue("matchType", out l) && int.TryParse(l, out savedMatchType) ? Math.Max(0, Math.Min(1, savedMatchType)) : 0;
            if (settings.TryGetValue("lanHost", out l)) hostIp.Text = l;
            if (settings.TryGetValue("playerName", out l)) customName.Text = CleanPlayerName(l);
            ApplyTexts();
            mode.SelectedIndex = savedMode;
            matchType.SelectedIndex = savedMatchType;
            LoadMatchIni();
            loading = false;

            // the folder must be complete (QLLocal.exe alone, e.g. from the build folder, can't run)
            var missing = new List<string>();
            foreach (var f in new[] { @"data\catalog.json", @"qlhost\qlhost.dll", @"ue4ss\UE4SS.dll", @"ue4ss\Mods\QLBot\Scripts\bot.lua" })
                if (!File.Exists(Path.Combine(root, f))) missing.Add(f);
            if (missing.Count > 0)
            {
                Log(Lang.T("Files are missing next to QLLocal.exe: ", "Рядом с QLLocal.exe не хватает файлов: ") + string.Join(", ", missing) +
                    Lang.T(".\nUnpack the whole archive and run QLLocal.exe from the unpacked folder.",
                           ".\nРаспакуйте архив целиком и запускайте QLLocal.exe из распакованной папки."));
                gameLabel.Text = Lang.T("Incomplete launcher folder: ", "Неполная папка лаунчера: ") + root;
                play.Enabled = false;
                return;
            }
            game = new Game(root, Log);
            string overrideDir;
            settings.TryGetValue("gameDir", out overrideDir);
            if (!game.FindGame(overrideDir))
            {
                Log(Lang.T("TimeWatch (Quantum League) was not found in your Steam libraries.",
                           "Игра TimeWatch (Quantum League) не найдена в библиотеках Steam."));
                using (var d = new FolderBrowserDialog { Description = Lang.T("Select the TimeWatch game folder (the one with Launch_Game.exe)",
                                                                              "Укажите папку игры TimeWatch (в ней лежит Launch_Game.exe)") })
                    if (d.ShowDialog(this) == DialogResult.OK && game.FindGame(d.SelectedPath))
                        WriteSetting("gameDir", d.SelectedPath);
                if (game.GameDir == null)
                {
                    gameLabel.Text = Lang.T("Game not found — install TimeWatch in Steam and restart the launcher.",
                                            "Игра не найдена — установите TimeWatch в Steam и перезапустите лаунчер.");
                    play.Enabled = false;
                    return;
                }
            }
            ready = true;
            ApplyTexts();
            Log(Lang.T("Ready. Press Play.", "Готово. Нажмите «Играть»."));
        }

        // ---------------------------------------------------------------- settings
        string SettingsFile { get { return Path.Combine(root, "launcher.ini"); } }

        void LoadSettings()
        {
            try
            {
                foreach (var l in File.ReadAllLines(SettingsFile))
                {
                    int i = l.IndexOf('=');
                    if (i > 0) settings[l.Substring(0, i).Trim()] = l.Substring(i + 1).Trim();
                }
            }
            catch { }
        }

        void WriteSetting(string key, string value)
        {
            settings[key] = value;
            var sb = new StringBuilder();
            foreach (var kv in settings) sb.Append(kv.Key).Append('=').Append(kv.Value).Append("\r\n");
            try { File.WriteAllText(SettingsFile, sb.ToString()); } catch { }
        }

        static string CleanPlayerName(string value)
        {
            if (string.IsNullOrWhiteSpace(value)) return "";
            var b = new StringBuilder();
            foreach (char c in value.Trim())
            {
                if (char.IsControl(c)) continue;
                if (b.Length >= 24) break;
                b.Append(c);
            }
            return b.ToString().Trim();
        }

        // ---------------------------------------------------------------- match.ini
        string MatchIni { get { return Path.Combine(root, "match.ini"); } }

        void LoadMatchIni()
        {
            string m = "random"; int p = 1;
            try
            {
                foreach (var l in File.ReadAllLines(MatchIni))
                {
                    var t = l.Trim();
                    if (t.StartsWith("map=")) m = t.Substring(4).Trim();
                    else if (t.StartsWith("points=")) int.TryParse(t.Substring(7).Trim(), out p);
                }
            }
            catch { }
            map.SelectedIndex = 0;
            for (int i = 0; i < Maps.Length; i++)
                if (string.Equals(Maps[i][2], m, StringComparison.OrdinalIgnoreCase)) map.SelectedIndex = i;
            points.Value = Math.Max(1, Math.Min(5, p));
        }

        void SaveMatchIni()
        {
            string m = Maps[Math.Max(0, map.SelectedIndex)][2];
            string fullTwoVTwo = mode.SelectedIndex == 1 && matchType.SelectedIndex == 1 ? "1" : "0";
            var lines = File.Exists(MatchIni) ? new List<string>(File.ReadAllLines(MatchIni)) :
                new List<string>(new[] { "[match]", "map=random", "points=1", "loop=0", "clones=0", "wait_for_full_2v2=0" });
            bool hasWaitSetting = false;
            for (int i = 0; i < lines.Count; i++)
            {
                if (lines[i].TrimStart().StartsWith("map=")) lines[i] = "map=" + m;
                else if (lines[i].TrimStart().StartsWith("points=")) lines[i] = "points=" + points.Value;
                else if (lines[i].TrimStart().StartsWith("wait_for_full_2v2=")) { lines[i] = "wait_for_full_2v2=" + fullTwoVTwo; hasWaitSetting = true; }
            }
            if (!hasWaitSetting) lines.Add("wait_for_full_2v2=" + fullTwoVTwo);
            File.WriteAllLines(MatchIni, lines);
        }

        void SaveQueueMode()
        {
            try { File.WriteAllText(Path.Combine(root, "ql_queue.txt"), matchType.SelectedIndex == 1 ? "Party2v2" : "Single"); }
            catch (Exception ex) { Log(Lang.T("Could not save match type: ", "Не удалось сохранить тип матча: ") + ex.Message); }
        }

        void OnSettingsChanged()
        {
            if (loading) return;
            try { SaveMatchIni(); }
            catch (Exception ex) { Log(Lang.T("Could not write match.ini: ", "Не удалось записать match.ini: ") + ex.Message); return; }
            if (Running) Log(Lang.T("Settings saved — they apply from the next match.", "Настройки сохранены — применятся к следующему матчу."));
        }

        // ---------------------------------------------------------------- play
        void OnPlay(object sender, EventArgs e)
        {
            if (Running)
            {
                cancel = true;
                play.Enabled = false;
                Log(Lang.T("Stopping the server...", "Останавливаю сервер..."));
                if (mode.SelectedIndex != 2 && mode.SelectedIndex != 3) Game.KillHosts();
                return;
            }
            if (!ready) return;
            int selectedMode = mode.SelectedIndex;
            string targetHost = hostIp.Text.Trim();
            string displayName = CleanPlayerName(customName.Text);
            customName.Text = displayName;
            WriteSetting("playerName", displayName);
            if (selectedMode == 2)
            {
                IPAddress parsed;
                if (!IPAddress.TryParse(targetHost, out parsed) || parsed.AddressFamily != AddressFamily.InterNetwork)
                {
                    MessageBox.Show(this, Lang.T("Enter the host's IPv4 address (for example, 192.168.1.25).", "Introduce la dirección IPv4 del anfitrión (por ejemplo, 192.168.1.25)."), Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
                    return;
                }
            }
            try { SaveMatchIni(); } catch (Exception ex) { Log(Lang.T("Could not write match.ini: ", "Не удалось записать match.ini: ") + ex.Message); }
            bool withBots = selectedMode == 0 && bots.Checked;
            bool hostLan = selectedMode == 1;
            bool joinLan = selectedMode == 2;
            bool noSteamProbe = selectedMode == 3;
            string queueMode = matchType.SelectedIndex == 1 ? "Party2v2" : "Single";
            if (hostLan) SaveQueueMode();
            if ((joinLan || noSteamProbe) && Game.SteamRunning())
            {
                MessageBox.Show(this, Lang.T("Close Steam completely before this experimental Null/IP launch.", "Cierra Steam completamente antes de este inicio experimental Null/IP."),
                                Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            if ((hostLan || joinLan || noSteamProbe) && Game.ClientRunning())
            {
                MessageBox.Show(this, Lang.T("Close the already running game first, then start this LAN role so its backend address is applied.",
                                             "Cierra primero el juego que ya está abierto y luego inicia este modo LAN para aplicar la dirección del backend."),
                                Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            cancel = false;
            bots.Enabled = false;
            mode.Enabled = hostIp.Enabled = customName.Enabled = refreshRooms.Enabled = rooms.Enabled = false;
            worker = new Thread(() => Run(withBots, hostLan, joinLan, noSteamProbe, targetHost, displayName, queueMode)) { IsBackground = true };
            worker.Start();
            play.Text = Lang.T("Stop server", "Остановить сервер");
        }

        void Run(bool withBots, bool hostLan, bool joinLan, bool noSteamProbe, string targetHost, string displayName, string queueMode)
        {
            bool startedHost = false;
            LanRoomHost roomHost = null;
            try
            {
                if (!noSteamProbe && !hostLan && !joinLan && !Game.SteamRunning())
                {
                    Log(Lang.T("Steam is not running — starting it...", "Steam не запущен — запускаю..."));
                    try { Process.Start("steam://open/main"); } catch { }
                    for (int i = 0; i < 90 && !Game.SteamRunning() && !cancel; i++) Thread.Sleep(1000);
                    if (!Game.SteamRunning())
                        throw new Exception(Lang.T("Steam did not start. Start Steam, log in and press Play again.",
                                                   "Steam не запустился. Запустите Steam, войдите в аккаунт и нажмите «Играть» снова."));
                    Thread.Sleep(8000);   // let it log in
                }
                if (backend == null)
                {
                    backend = new Backend(root, Path.Combine(root, "player_save.json"), Log);
                    backend.Start();
                }
                backend.CustomUserName = displayName;
                backend.GameHost = joinLan ? targetHost : "127.0.0.1";
                bool nullIpAttempt = joinLan || noSteamProbe;
                if (joinLan || noSteamProbe)
                {
                    if (noSteamProbe)
                        Log(Lang.T("Starting isolated no-Steam diagnostic profile. The launcher will not start Steam; the game/EAC may still require it.",
                                   "Iniciando perfil de diagnóstico aislado sin Steam. El lanzador no inicia Steam; el juego/EAC aún podrían exigirlo."));
                    else
                        Log(Lang.T("Join target set to ", "Destino de unión configurado: ") + targetHost + ":7777. " +
                            Lang.T("This is not a connection confirmation.", "Esto no confirma que exista conexión."));
                    if (!Game.ClientRunning()) game.StartClient(backend.Port, joinLan || noSteamProbe, displayName, joinLan ? targetHost : null);
                    bool steamStartedByBootstrap = false;
                    for (int i = 0; i < 180 && !Game.ClientRunning() && !cancel; i++)
                    {
                        if (nullIpAttempt && !steamStartedByBootstrap && Game.SteamRunning())
                        {
                            steamStartedByBootstrap = true;
                            Log(Lang.T("Steam was started by the game/EAC bootstrap; this run is not a Steam-free result.",
                                       "El arranque del juego/EAC inició Steam; esta ejecución no cuenta como resultado sin Steam."));
                        }
                        Thread.Sleep(1000);
                    }
                    if (nullIpAttempt && !steamStartedByBootstrap && Game.SteamRunning())
                        Log(Lang.T("Steam was started by the game/EAC bootstrap; this run is not a Steam-free result.",
                                   "El arranque del juego/EAC inició Steam; esta ejecución no cuenta como resultado sin Steam."));
                    if (Game.ClientRunning()) Log(joinLan
                        ? Lang.T("Game started with a direct-connect attempt to ", "El juego se inició con un intento de conexión directa a ") + targetHost + ":7777. " +
                            Lang.T("Check the game log for the result.", "Revisa el registro del juego para ver el resultado.")
                        : Lang.T("Game started. In the game, press Play and choose casual 1v1/2v2 to request a match.", "El juego se inició. Dentro, pulsa «Jugar» y elige una partida casual 1v1/2v2 para buscar."));
                    else if (!cancel) Log(Lang.T("The game did not start within 3 minutes (check Steam and EasyAntiCheat).", "El juego no se inició en 3 minutos (revisa Steam y EasyAntiCheat)."));
                    while (Game.ClientRunning() && !cancel) Thread.Sleep(2000);
                    return;
                }
                game.EnsureHostExe();
                game.WriteHostConfig(hostLan);
                if (hostLan) File.WriteAllText(Path.Combine(root, "ql_queue.txt"), queueMode);
                bool clientWasRunning = Game.ClientRunning();
                if (clientWasRunning)
                    Log(Lang.T("The game is already running — once the server is ready, just press Play in it again.",
                               "Игра уже запущена — когда сервер будет готов, просто снова нажмите в ней «Играть»."));
                startedHost = true;
                var host = game.StartHost(backend.Port, withBots, hostLan, hostLan, () => cancel);
                if (cancel) return;
                if (host == null)
                    throw new Exception(Lang.T("the server failed to start 3 times in a row. Logs: ", "сервер не запустился 3 раза подряд. Логи: ") + game.HostUserDir);
                Log(Lang.T("Server ready.", "Сервер готов."));
                if (hostLan)
                {
                    try { roomHost = new LanRoomHost(root); Log(Lang.T("LAN room discovery is active on UDP 27999.", "Обнаружение LAN-комнат включено на UDP 27999.")); }
                    catch (Exception ex) { Log(Lang.T("Room discovery could not start: ", "Не удалось запустить поиск комнат: ") + ex.Message); }
                }
                if (!hostLan && !Game.ClientRunning())
                {
                    Log(Lang.T("Starting the game...", "Запускаю игру..."));
                    game.StartClient(backend.Port);
                    for (int i = 0; i < 180 && !Game.ClientRunning() && !cancel; i++) Thread.Sleep(1000);
                }
                if (hostLan)
                    Log(Lang.T("Host ready. Play in the visible server window; your friend should use Join a LAN match and enter this PC's LAN IPv4 address.",
                               "Anfitrión listo. Juega en la ventana visible del servidor; tu amigo debe elegir «Unirse» e introducir la IPv4 local de este PC."));
                else if (Game.ClientRunning())
                    Log(Lang.T("The game is running. In the game: Play → a casual 1v1 or 2v2 match.\nMap and rounds can be changed here at any time — from the next match on.",
                               "Игра запущена. В игре: Играть → обычный матч 1 на 1 или 2 на 2.\nКарту и число раундов можно менять прямо здесь — со следующего матча."));
                else if (!cancel)
                    Log(Lang.T("The game did not start within 3 minutes (check Steam and EasyAntiCheat).",
                               "Игра не запустилась за 3 минуты (проверьте Steam и EasyAntiCheat)."));
                if (hostLan)
                    while (!host.HasExited && !cancel) Thread.Sleep(2000);
                else
                    while (Game.ClientRunning() && !cancel) Thread.Sleep(2000);
                if (!cancel) Log(Lang.T("The game was closed.", "Игра закрыта."));
            }
            catch (Exception ex)
            {
                Log(Lang.T("Error: ", "Ошибка: ") + ex.Message);
            }
            finally
            {
                if (roomHost != null) roomHost.Dispose();
                if (startedHost) Game.KillHosts();
                Log(joinLan || noSteamProbe ? Lang.T("Client stopped.", "Клиент остановлен.") : Lang.T("Server stopped.", "Сервер остановлен."));
                if (!IsDisposed)
                    BeginInvoke((Action)(() =>
                    {
                        play.Text = Lang.T("Play", "Играть");
                        play.Enabled = true;
                        bots.Enabled = true;
                        mode.Enabled = hostIp.Enabled = customName.Enabled = refreshRooms.Enabled = rooms.Enabled = true;
                        UpdateModeUi();
                    }));
            }
        }

        void OnClosing(object sender, FormClosingEventArgs e)
        {
            cancel = true;
            if (mode.SelectedIndex != 2 && mode.SelectedIndex != 3) Game.KillHosts();
            if (backend != null) backend.Stop();
            try { if (logFile != null) logFile.Dispose(); } catch { }
        }
    }

    static class Program
    {
        [STAThread]
        static void Main()
        {
            bool created;
            using (new Mutex(true, "QLLocalLauncher", out created))
            {
                if (!created)
                {
                    MessageBox.Show("The launcher is already running.\nЛаунчер уже запущен.", "Quantum League");
                    return;
                }
                Application.EnableVisualStyles();
                Application.SetCompatibleTextRenderingDefault(false);
                Application.Run(new MainForm());
            }
        }
    }
}
