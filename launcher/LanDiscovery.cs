using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;

namespace QLLocal
{
    public sealed class LanRoom
    {
        public string Address, Name, Mode, Map;
        public override string ToString() { return Name + "  |  " + Mode + "  |  " + Map + "  |  " + Address; }
    }

    // Small LAN-only UDP query/reply. It is not an Internet-wide lobby service.
    public sealed class LanRoomHost : IDisposable
    {
        public const int Port = 27999;
        readonly UdpClient socket;
        readonly Thread thread;
        volatile bool stopped;
        readonly string mode, map;

        public LanRoomHost(string root)
        {
            string queue = "Single", selectedMap = "random";
            try { queue = File.ReadAllText(Path.Combine(root, "ql_queue.txt")).Trim(); } catch { }
            try
            {
                foreach (string line in File.ReadAllLines(Path.Combine(root, "match.ini")))
                    if (line.TrimStart().StartsWith("map=", StringComparison.OrdinalIgnoreCase)) selectedMap = line.Substring(line.IndexOf('=') + 1).Trim();
            }
            catch { }
            mode = queue.IndexOf("2v2", StringComparison.OrdinalIgnoreCase) >= 0 ? "2v2" : "1v1";
            map = selectedMap;
            socket = new UdpClient(Port);
            socket.EnableBroadcast = true;
            thread = new Thread(Respond) { IsBackground = true, Name = "QL LAN room discovery" };
            thread.Start();
        }

        void Respond()
        {
            var endpoint = new IPEndPoint(IPAddress.Any, 0);
            while (!stopped)
            {
                try
                {
                    byte[] query = socket.Receive(ref endpoint);
                    if (Encoding.ASCII.GetString(query) != "QLL_QUERY_V1") continue;
                    string payload = "QLL_ROOM_V1|" + Uri.EscapeDataString(Environment.MachineName) + "|" + mode + "|" + Uri.EscapeDataString(map);
                    byte[] response = Encoding.UTF8.GetBytes(payload);
                    socket.Send(response, response.Length, endpoint);
                }
                catch (ObjectDisposedException) { break; }
                catch (SocketException) { if (!stopped) Thread.Sleep(100); }
                catch { }
            }
        }

        public void Dispose()
        {
            stopped = true;
            try { socket.Close(); } catch { }
            try { thread.Join(500); } catch { }
        }
    }

    public static class LanRoomScanner
    {
        public static List<LanRoom> Scan(int timeoutMs)
        {
            var rooms = new List<LanRoom>();
            using (var socket = new UdpClient(0))
            {
                socket.EnableBroadcast = true;
                socket.Client.ReceiveTimeout = 200;
                byte[] query = Encoding.ASCII.GetBytes("QLL_QUERY_V1");
                var broadcast = new IPEndPoint(IPAddress.Broadcast, LanRoomHost.Port);
                socket.Send(query, query.Length, broadcast);
                DateTime end = DateTime.UtcNow.AddMilliseconds(timeoutMs);
                while (DateTime.UtcNow < end)
                {
                    try
                    {
                        var from = new IPEndPoint(IPAddress.Any, 0);
                        string[] parts = Encoding.UTF8.GetString(socket.Receive(ref from)).Split('|');
                        if (parts.Length != 4 || parts[0] != "QLL_ROOM_V1") continue;
                        var room = new LanRoom { Address = from.Address.ToString(), Name = Uri.UnescapeDataString(parts[1]), Mode = parts[2], Map = Uri.UnescapeDataString(parts[3]) };
                        bool duplicate = false;
                        foreach (var old in rooms) if (old.Address == room.Address) { duplicate = true; break; }
                        if (!duplicate) rooms.Add(room);
                    }
                    catch (SocketException) { }
                }
            }
            return rooms;
        }
    }
}
