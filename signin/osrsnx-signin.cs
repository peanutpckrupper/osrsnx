// SPDX-License-Identifier: MIT
// osrsnx Sign-in: signs a Nintendo Switch 2 running osrsnx in to a Jagex
// account, with this PC's own browser.
//
// The console cannot show Jagex's sign-in page (its browser refuses osrsnx's
// process), so the page opens here. Jagex ends the sign-in by sending the
// browser to com.jagex.mobilesdk.android.osrs:/oauth2redirect?code=..., an
// address only the OSRS app understands; while this window is open that
// address is registered to this program for the Windows user (no admin
// rights), so the browser hands it over and it goes back to the console. The
// console made the request, keeps its secret half (PKCE) and checks it: it
// exchanges the code for the account's tokens itself.
//
// With the console (osrsnx, source/jagex_auth.c):
//   UDP 28774  "OSRSNX-DISCOVER 1" broadcast here; consoles waiting for a
//              sign-in answer "OSRSNX-HERE 1 <tcp port> <name>"
//   TCP 28773  HELLO 1 -> URL <page>;  REDIRECT <url> -> OK | ERR <message>;
//              CANCEL -> OK
//
// Builds with the C# compiler every Windows has (build.bat), C# 5,
// .NET Framework 4.x.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Pipes;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

[assembly: System.Reflection.AssemblyTitle("osrsnx Sign-in")]
[assembly: System.Reflection.AssemblyProduct("osrsnx")]
[assembly: System.Reflection.AssemblyVersion("1.0.0.0")]

namespace Osrsnx
{
    static class Program
    {
        public const string Scheme = "com.jagex.mobilesdk.android.osrs";
        public const string PipeName = "osrsnx-signin";
        public const int DiscoveryPort = 28774;
        public const int DefaultTcpPort = 28773;

        [STAThread]
        static int Main(string[] args)
        {
            // Started by the browser with the redirect: hand it to the window.
            if (args.Length > 0 && args[0].StartsWith(Scheme + ":", StringComparison.OrdinalIgnoreCase))
                return HandOver(args[0]);

            bool first;
            using (var single = new Mutex(true, "Local\\osrsnx-signin-window", out first))
            {
                if (!first)
                {
                    MessageBox.Show("osrsnx Sign-in is already open.", "osrsnx Sign-in",
                                    MessageBoxButtons.OK, MessageBoxIcon.Information);
                    return 0;
                }
                Application.EnableVisualStyles();
                Application.SetCompatibleTextRenderingDefault(false);
                Register();
                try
                {
                    Application.Run(new MainForm());
                }
                finally
                {
                    Unregister();
                }
            }
            return 0;
        }

        static int HandOver(string url)
        {
            try
            {
                using (var pipe = new NamedPipeClientStream(".", PipeName, PipeDirection.Out))
                {
                    pipe.Connect(3000);
                    byte[] b = Encoding.UTF8.GetBytes(url + "\n");
                    pipe.Write(b, 0, b.Length);
                    pipe.Flush();
                }
                return 0;
            }
            catch (Exception)
            {
                MessageBox.Show("The sign-in finished, but the osrsnx Sign-in window is closed.\n\n" +
                                "Open osrsnx Sign-in and sign in again.", "osrsnx Sign-in",
                                MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return 1;
            }
        }

        // The redirect's scheme, for this Windows user, while the window is open.
        static void Register()
        {
            string exe = Application.ExecutablePath;
            using (RegistryKey k = Registry.CurrentUser.CreateSubKey(@"Software\Classes\" + Scheme))
            {
                k.SetValue("", "URL:osrsnx Sign-in");
                k.SetValue("URL Protocol", "");
                using (RegistryKey icon = k.CreateSubKey("DefaultIcon"))
                    icon.SetValue("", "\"" + exe + "\",0");
                using (RegistryKey cmd = k.CreateSubKey(@"shell\open\command"))
                    cmd.SetValue("", "\"" + exe + "\" \"%1\"");
            }
        }

        static void Unregister()
        {
            try
            {
                Registry.CurrentUser.DeleteSubKeyTree(@"Software\Classes\" + Scheme, false);
            }
            catch (Exception)
            {
            }
        }
    }

    class Console
    {
        public IPAddress Address;
        public int Port;
        public string Name;
        public override string ToString()
        {
            return Name + " at " + Address;
        }
    }

    class MainForm : Form
    {
        readonly ListBox consoles = new ListBox();
        readonly TextBox manual = new TextBox();
        readonly Button signIn = new Button();
        readonly Button cancel = new Button();
        readonly Label status = new Label();
        readonly System.Windows.Forms.Timer discoverTimer = new System.Windows.Forms.Timer();

        TcpClient connection;   // to the console, during a sign-in
        StreamReader fromConsole;
        StreamWriter toConsole;
        Thread pipeThread;
        volatile bool busy;

        public MainForm()
        {
            Text = "osrsnx Sign-in";
            AutoScaleMode = AutoScaleMode.Dpi;
            Font = new Font("Segoe UI", 9.75f);
            ClientSize = new Size(520, 330);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;

            var intro = new Label
            {
                Text = "1. On the Switch 2, start osrsnx and tap \"Sign in with Jagex\".\n" +
                       "2. Choose the console below and press Sign in: Jagex's page opens in your browser.\n" +
                       "3. Sign in. When the browser asks to open osrsnx Sign-in, allow it.",
                Location = new Point(12, 10),
                Size = new Size(496, 60)
            };
            var found = new Label { Text = "Consoles waiting for a sign-in:", Location = new Point(12, 76), AutoSize = true };
            consoles.Location = new Point(12, 98);
            consoles.Size = new Size(496, 80);
            consoles.SelectedIndexChanged += delegate { UpdateButtons(); };
            var orIp = new Label { Text = "Or its IP address (hbmenu shows it):", Location = new Point(12, 190), AutoSize = true };
            manual.Location = new Point(250, 187);
            manual.Size = new Size(258, 24);
            manual.TextChanged += delegate { UpdateButtons(); };
            signIn.Text = "Sign in";
            signIn.Location = new Point(312, 222);
            signIn.Size = new Size(96, 32);
            signIn.Click += delegate { StartSignIn(); };
            cancel.Text = "Cancel";
            cancel.Location = new Point(412, 222);
            cancel.Size = new Size(96, 32);
            cancel.Enabled = false;
            cancel.Click += delegate { CancelSignIn(); };
            status.Location = new Point(12, 264);
            status.Size = new Size(496, 56);
            status.Text = "Looking for consoles...";
            Controls.AddRange(new Control[] { intro, found, consoles, orIp, manual, signIn, cancel, status });
            AcceptButton = signIn;

            discoverTimer.Interval = 3000;
            discoverTimer.Tick += delegate { Discover(); };
            Shown += delegate { Discover(); discoverTimer.Start(); };
            FormClosing += delegate { CancelSignIn(); };
            UpdateButtons();
        }

        void UpdateButtons()
        {
            signIn.Enabled = !busy && (consoles.SelectedItem != null || manual.Text.Trim().Length > 0);
            cancel.Enabled = busy;
        }

        void SetStatus(string s)
        {
            if (InvokeRequired)
            {
                BeginInvoke((MethodInvoker)delegate { SetStatus(s); });
                return;
            }
            status.Text = s;
        }

        // ---- finding consoles: a broadcast on every network, answers for a second ----

        void Discover()
        {
            if (busy)
                return;
            var t = new Thread(delegate ()
            {
                var found = new List<Console>();
                try
                {
                    using (var udp = new UdpClient(0))
                    {
                        udp.EnableBroadcast = true;
                        byte[] q = Encoding.ASCII.GetBytes("OSRSNX-DISCOVER 1\n");
                        foreach (IPAddress b in BroadcastAddresses())
                        {
                            try { udp.Send(q, q.Length, new IPEndPoint(b, Program.DiscoveryPort)); }
                            catch (SocketException) { }
                        }
                        DateTime end = DateTime.UtcNow.AddMilliseconds(1200);
                        while (DateTime.UtcNow < end)
                        {
                            int left = (int)(end - DateTime.UtcNow).TotalMilliseconds;
                            if (left <= 0 || !udp.Client.Poll(left * 1000, SelectMode.SelectRead))
                                break;
                            var from = new IPEndPoint(IPAddress.Any, 0);
                            string a = Encoding.ASCII.GetString(udp.Receive(ref from)).Trim();
                            string[] p = a.Split(new[] { ' ' }, 4);
                            int port;
                            if (p.Length >= 3 && p[0] == "OSRSNX-HERE" && p[1] == "1" && int.TryParse(p[2], out port) &&
                                !found.Exists(c => c.Address.Equals(from.Address)))
                                found.Add(new Console { Address = from.Address, Port = port, Name = p.Length > 3 ? p[3] : "osrsnx" });
                        }
                    }
                }
                catch (Exception)
                {
                }
                BeginInvoke((MethodInvoker)delegate { ShowConsoles(found); });
            });
            t.IsBackground = true;
            t.Start();
        }

        static List<IPAddress> BroadcastAddresses()
        {
            var list = new List<IPAddress> { IPAddress.Broadcast };
            foreach (NetworkInterface ni in NetworkInterface.GetAllNetworkInterfaces())
            {
                if (ni.OperationalStatus != OperationalStatus.Up || ni.NetworkInterfaceType == NetworkInterfaceType.Loopback)
                    continue;
                foreach (UnicastIPAddressInformation u in ni.GetIPProperties().UnicastAddresses)
                {
                    if (u.Address.AddressFamily != AddressFamily.InterNetwork || u.IPv4Mask == null)
                        continue;
                    byte[] ip = u.Address.GetAddressBytes(), mask = u.IPv4Mask.GetAddressBytes();
                    var b = new byte[4];
                    for (int i = 0; i < 4; i++)
                        b[i] = (byte)(ip[i] | ~mask[i]);
                    list.Add(new IPAddress(b));
                }
            }
            return list;
        }

        void ShowConsoles(List<Console> found)
        {
            if (busy)
                return;
            object selected = consoles.SelectedItem;
            consoles.BeginUpdate();
            consoles.Items.Clear();
            foreach (Console c in found)
                consoles.Items.Add(c);
            consoles.EndUpdate();
            if (selected != null)
            {
                for (int i = 0; i < consoles.Items.Count; i++)
                    if (((Console)consoles.Items[i]).Address.Equals(((Console)selected).Address))
                        consoles.SelectedIndex = i;
            }
            else if (consoles.Items.Count == 1)
                consoles.SelectedIndex = 0;
            status.Text = found.Count > 0
                ? "Choose the console and press Sign in."
                : "No console is waiting for a sign-in yet. In osrsnx, tap \"Sign in with Jagex\"\n" +
                  "(same network as this PC), or type the console's IP address.";
            UpdateButtons();
        }

        // ---- the sign-in ----

        void StartSignIn()
        {
            IPAddress ip;
            int port = Program.DefaultTcpPort;
            if (manual.Text.Trim().Length > 0)
            {
                if (!IPAddress.TryParse(manual.Text.Trim(), out ip))
                {
                    status.Text = "That is not an IP address (for example 192.168.1.20).";
                    return;
                }
            }
            else
            {
                var c = (Console)consoles.SelectedItem;
                ip = c.Address;
                port = c.Port;
            }
            busy = true;
            discoverTimer.Stop();
            UpdateButtons();
            SetStatus("Connecting to " + ip + "...");
            var t = new Thread(delegate () { SignIn(ip, port); });
            t.IsBackground = true;
            t.Start();
        }

        void SignIn(IPAddress ip, int port)
        {
            try
            {
                connection = new TcpClient();
                IAsyncResult ar = connection.BeginConnect(ip, port, null, null);
                if (!ar.AsyncWaitHandle.WaitOne(5000) || !connection.Connected)
                    throw new IOException("no answer");
                connection.EndConnect(ar);
                NetworkStream ns = connection.GetStream();
                fromConsole = new StreamReader(ns, new UTF8Encoding(false));
                toConsole = new StreamWriter(ns, new UTF8Encoding(false)) { NewLine = "\n", AutoFlush = true };
            }
            catch (Exception)
            {
                Finish("The console at " + ip + " is not waiting for a sign-in.\n" +
                       "In osrsnx, tap \"Sign in with Jagex\" first, then press Sign in here.");
                return;
            }
            try
            {
                toConsole.WriteLine("HELLO 1");
                string line = fromConsole.ReadLine();
                if (line == null || !line.StartsWith("URL "))
                    throw new IOException("unexpected answer");
                string page = line.Substring(4);
                if (!page.StartsWith("https://", StringComparison.OrdinalIgnoreCase))
                    throw new IOException("not a web page");
                pipeThread = new Thread(WaitForRedirect);
                pipeThread.IsBackground = true;
                pipeThread.Start();
                Process.Start(page);
                SetStatus("Sign in on Jagex's page in your browser.\n" +
                          "When it asks to open osrsnx Sign-in, allow it.");
            }
            catch (Exception)
            {
                Finish("The console stopped answering. Try again.");
            }
        }

        // The browser starts this program again with the redirect; that copy
        // hands it over on a named pipe.
        void WaitForRedirect()
        {
            try
            {
                while (busy)
                {
                    using (var pipe = new NamedPipeServerStream(Program.PipeName, PipeDirection.In, 1,
                                                                PipeTransmissionMode.Byte, PipeOptions.Asynchronous))
                    {
                        IAsyncResult ar = pipe.BeginWaitForConnection(null, null);
                        while (busy && !ar.AsyncWaitHandle.WaitOne(500))
                        {
                        }
                        if (!busy)
                            return;
                        pipe.EndWaitForConnection(ar);
                        string url;
                        using (var r = new StreamReader(pipe, Encoding.UTF8))
                            url = (r.ReadLine() ?? "").Trim();
                        if (!url.StartsWith(Program.Scheme + ":", StringComparison.OrdinalIgnoreCase))
                            continue;
                        SetStatus("Signing the console in...");
                        toConsole.WriteLine("REDIRECT " + url);
                        string answer = fromConsole.ReadLine();
                        if (answer == "OK")
                            Finish("Signed in. The game on the console continues by itself;\n" +
                                   "later starts of osrsnx stay signed in. You can close this window.");
                        else if (answer != null && answer.StartsWith("ERR "))
                            Finish("The console could not sign in: " + answer.Substring(4));
                        else
                            Finish("The console stopped answering. Try again.");
                        return;
                    }
                }
            }
            catch (Exception e)
            {
                if (busy)
                    Finish("The sign-in stopped: " + e.Message);
            }
        }

        void CancelSignIn()
        {
            if (!busy)
                return;
            try
            {
                if (toConsole != null)
                {
                    toConsole.WriteLine("CANCEL");
                    fromConsole.ReadLine();
                }
            }
            catch (Exception)
            {
            }
            Finish("Cancelled.");
        }

        void Finish(string message)
        {
            if (InvokeRequired)
            {
                BeginInvoke((MethodInvoker)delegate { Finish(message); });
                return;
            }
            busy = false;
            try
            {
                if (connection != null)
                    connection.Close();
            }
            catch (Exception)
            {
            }
            connection = null;
            toConsole = null;
            fromConsole = null;
            status.Text = message;
            UpdateButtons();
            discoverTimer.Start();
            Activate();
        }
    }
}
