// Fake NGDBackend for Quantum League (port of backend.py + responses.py).
// The game talks to it over plain HTTP POST + JSON at -BackendURL=http://127.0.0.1:<port>.
using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace QLLocal
{
    public class Backend
    {
        readonly string root;          // release folder: catalog, save, ql_queue.txt
        readonly string saveFile;
        readonly Action<string> log;
        readonly JavaScriptSerializer json = new JavaScriptSerializer { MaxJsonLength = 64 * 1024 * 1024 };
        readonly object sync = new object();
        TcpListener listener;
        Dictionary<string, object> save;
        Dictionary<string, object> catalog;
        string userName = "Player";
        public string CustomUserName = "";
        readonly Dictionary<string, int> tickets = new Dictionary<string, int>();
        public int Port { get; private set; }
        // Address advertised to game clients by matchmaking-poll. In LAN join mode,
        // this is the host PC's private IPv4 address.
        public string GameHost = "127.0.0.1";
        public int GamePort = 7777;

        public Backend(string root, string saveFile, Action<string> log)
        {
            this.root = root;
            this.saveFile = saveFile;
            this.log = log;
        }

        public void Start()
        {
            catalog = json.Deserialize<Dictionary<string, object>>(File.ReadAllText(Path.Combine(root, "data", "catalog.json")));
            save = LoadSave();
            foreach (int p in new[] { 8080, 18080, 28080, 38080 })
            {
                try
                {
                    listener = new TcpListener(IPAddress.Loopback, p);
                    listener.Start();
                    Port = p;
                    break;
                }
                catch (SocketException) { listener = null; }
            }
            if (listener == null) throw new Exception(Lang.T("no free port for the backend (8080, 18080, ...)", "нет свободного порта для бэкенда (8080, 18080, ...)"));
            var t = new Thread(AcceptLoop) { IsBackground = true, Name = "backend" };
            t.Start();
            log(Lang.T("Backend started: ", "Бэкенд запущен: ") + "http://127.0.0.1:" + Port);
        }

        public void Stop()
        {
            try { if (listener != null) listener.Stop(); } catch { }
        }

        void AcceptLoop()
        {
            while (true)
            {
                TcpClient c;
                try { c = listener.AcceptTcpClient(); }
                catch { return; }
                var t = new Thread(() => Serve(c)) { IsBackground = true };
                t.Start();
            }
        }

        // HTTP/1.1 with keep-alive: several requests per connection.
        void Serve(TcpClient c)
        {
            using (c)
            {
                try
                {
                    var s = c.GetStream();
                    while (true)
                    {
                        string method, path; int len;
                        if (!ReadHead(s, out method, out path, out len)) return;
                        var body = new byte[len];
                        int got = 0;
                        while (got < len)
                        {
                            int n = s.Read(body, got, len - got);
                            if (n <= 0) return;
                            got += n;
                        }
                        byte[] resp = Handle(path, Encoding.UTF8.GetString(body));
                        var head = Encoding.ASCII.GetBytes("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                                                           + resp.Length + "\r\n\r\n");
                        s.Write(head, 0, head.Length);
                        s.Write(resp, 0, resp.Length);
                    }
                }
                catch { }
            }
        }

        static bool ReadHead(Stream s, out string method, out string path, out int len)
        {
            method = path = null; len = 0;
            var sb = new StringBuilder();
            int b;
            while ((b = s.ReadByte()) >= 0)
            {
                sb.Append((char)b);
                int n = sb.Length;
                if (n >= 4 && sb[n - 1] == '\n' && sb[n - 2] == '\r' && sb[n - 3] == '\n' && sb[n - 4] == '\r') break;
                if (sb.Length > 65536) return false;
            }
            if (b < 0) return false;
            var lines = sb.ToString().Split(new[] { "\r\n", "\n" }, StringSplitOptions.None);
            var first = lines[0].Split(' ');
            if (first.Length < 2) return false;
            method = first[0]; path = first[1];
            foreach (var l in lines)
                if (l.StartsWith("Content-Length:", StringComparison.OrdinalIgnoreCase))
                    int.TryParse(l.Substring(15).Trim(), out len);
            return true;
        }

        byte[] Handle(string path, string raw)
        {
            string ep = path.Trim('/');
            int q = ep.IndexOf('?');
            if (q >= 0) ep = ep.Substring(0, q);
            Dictionary<string, object> body = null;
            try { if (raw.Length > 0) body = json.Deserialize<Dictionary<string, object>>(raw); } catch { }
            if (body == null) body = new Dictionary<string, object>();
            object resp;
            lock (sync) resp = Dispatch(ep, body);
            return Encoding.UTF8.GetBytes(json.Serialize(resp));
        }

        static Dictionary<string, object> D(params object[] kv)
        {
            var d = new Dictionary<string, object>();
            for (int i = 0; i + 1 < kv.Length; i += 2) d[(string)kv[i]] = kv[i + 1];
            return d;
        }

        static string Str(Dictionary<string, object> b, string k)
        {
            object v;
            return b.TryGetValue(k, out v) && v != null ? Convert.ToString(v) : null;
        }

        object Dispatch(string ep, Dictionary<string, object> b)
        {
            switch (ep)
            {
                case "login-steam":
                    {
                        var n = string.IsNullOrWhiteSpace(CustomUserName) ? Str(b, "userName") : CustomUserName.Trim();
                        if (!string.IsNullOrEmpty(n)) userName = n;
                        var d = PlayerData();
                        d["isf2pactive"] = true; d["accessstatus"] = 2; d["oldaccessstatus"] = 2; d["hasnewaccessstatus"] = false;
                        log(Lang.T("Player logged in: ", "Игрок вошёл: ") + userName);
                        return d;
                    }
                case "player-profile": return PlayerData();
                case "player-inventory": return Inventory();
                case "server-gameconfig": return D();
                case "matchmaking-start":
                    {
                        // qlhost.dll reads the chosen queue: "Single" = 1v1, "Party2v2" = 2v2
                        var rule = Str(b, "ruleName") ?? "";
                        try { File.WriteAllText(Path.Combine(root, "ql_queue.txt"), rule); } catch { }
                        var ticket = "ticket-" + Guid.NewGuid().ToString("N").Substring(0, 8);
                        tickets[ticket] = 0;
                        log(Lang.T("Match search: ", "Поиск матча: ") + (rule.ToLowerInvariant().Contains("2v2") ? "2v2" : "1v1"));
                        return D("TicketId", ticket);
                    }
                case "matchmaking-poll":
                case "gamesession-poll":
                    {
                        var t = Str(b, "ticketid") ?? "";
                        int n; tickets.TryGetValue(t, out n);
                        tickets[t] = n + 1;
                        if (n < 1) return D("Status", "SEARCHING");
                        return D("Status", "COMPLETED",
                                 "PlayerSessionId", "psess-" + Guid.NewGuid().ToString("N").Substring(0, 8),
                                 "IpAddress", GameHost, "Port", GamePort,
                                 // the client reads element [3] of the ARN split on ':' unchecked
                                 "GameSessionArn", "arn:aws:gamelift:eu-central-1::gamesession/fleet-local/local/gsess-1");
                    }
                case "matchmaking-stop":
                case "gamesession-stop": return D("success", true);
                case "player-news": return D("news", new object[0]);
                case "tournament-getleaderboard": return D("table", new object[0]);
                case "tournament-getscore": return D();
                case "global-topleaderboard": return D("boardEntries", new object[0]);
                case "registry-set":
                    {
                        object put;
                        if (b.TryGetValue("put", out put) && put is Dictionary<string, object>)
                        {
                            var reg = Registry();
                            foreach (var kv in (Dictionary<string, object>)put) reg[kv.Key] = kv.Value;
                            StoreSave();
                        }
                        return D("success", true);
                    }
                case "player-onboardingrewards":
                    {
                        var code = Str(b, "completedTutorialCode");
                        var claimed = Claimed();
                        if (!string.IsNullOrEmpty(code) && !claimed.Contains(code)) { claimed.Add(code); StoreSave(); }
                        return D("success", true, "rewardedItems", new object[0]);
                    }
                default: return D();
            }
        }

        Dictionary<string, object> Registry()
        {
            object r;
            if (!save.TryGetValue("registry", out r) || !(r is Dictionary<string, object>))
                save["registry"] = r = new Dictionary<string, object>();
            return (Dictionary<string, object>)r;
        }

        List<object> Claimed()
        {
            object r;
            save.TryGetValue("claimedOnboardingRewards", out r);
            var l = r is ArrayList ? new List<object>(((ArrayList)r).ToArray()) : (r as List<object> ?? (r is object[] ? new List<object>((object[])r) : new List<object>()));
            save["claimedOnboardingRewards"] = l;
            return l;
        }

        Dictionary<string, object> PlayerData()
        {
            var stats = D("casualSingleWins", 0, "casualSingleLosses", 0, "casualDoublesWins", 0, "casualDoublesLosses", 0,
                          "rankedSingleWins", 0, "rankedSingleLosses", 0, "rankedDoublesWins", 0, "rankedDoublesLosses", 0,
                          "rankedElo", 1000, "casualElo", 1000, "xp", 0, "level", 10, "coins", 0, "battlePoints", 0,
                          "timedRewards", D("claimedRewardIndex", 0),
                          "battlePass", D("rewardTrackID", "", "isPremium", true),
                          "claimedOnboardingRewards", Claimed().ToArray());
            return D("accountticket", "local-ticket", "userId", Convert.ToString(save["userId"]),
                     "profile", D("userName", userName), "wallet", D("coins", 0), "level", 10,
                     "stats", stats, "onboardingRewards", new object[0], "registry", Registry());
        }

        static Dictionary<string, object> StoreItem(object sku)
        {
            // enums as numbers: rarity 0 Common, availability 0 Available, requirement 1 = PlayerLevel
            return D("sku", sku, "rarity", 0, "availability", 0, "requirements", new object[] { D("type", 1, "value", 0) });
        }

        Dictionary<string, object> Inventory()
        {
            var store = new Dictionary<string, object>();
            var owned = new List<object>();
            foreach (var kind in catalog)
            {
                var list = new List<object>();
                foreach (var e0 in (IEnumerable)kind.Value)
                {
                    var e = (Dictionary<string, object>)e0;
                    var styles = new List<object>();
                    foreach (var st in (IEnumerable)e["styles"]) { styles.Add(StoreItem(st)); owned.Add(D("sku", st)); }
                    list.Add(D("item", StoreItem(e["sku"]), "styles", styles));
                    owned.Add(D("sku", e["sku"]));
                }
                store[kind.Key] = list;
            }
            // everything is unlocked on the local server
            return D("userItems", owned, "storeItems", store);
        }

        Dictionary<string, object> LoadSave()
        {
            Dictionary<string, object> s = null;
            try { if (File.Exists(saveFile)) s = json.Deserialize<Dictionary<string, object>>(File.ReadAllText(saveFile)); } catch { }
            if (s == null)
            {
                // a new player: the tutorial is done (it needs the real online services)
                var done = new object[] { "Timeloop", "QuantumDeath", "HealtOrbs", "CapturePoint" };
                var reg = new Dictionary<string, object>();
                foreach (string k in done) reg[k] = true;
                s = D("registry", reg, "claimedOnboardingRewards", new List<object>(done));
            }
            if (!s.ContainsKey("userId")) s["userId"] = "local-" + Guid.NewGuid().ToString("N").Substring(0, 8);
            save = s;
            StoreSave();
            return s;
        }

        void StoreSave()
        {
            try { File.WriteAllText(saveFile, json.Serialize(save)); } catch (Exception e) { log(Lang.T("Could not save the profile: ", "Не удалось сохранить профиль: ") + e.Message); }
        }
    }
}
