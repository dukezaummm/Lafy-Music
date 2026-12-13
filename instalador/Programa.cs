// Lafy Music - ponto de entrada. Abre o servidor local e a interface numa janela propria (Edge ou Chrome em modo app).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Threading;
using System.Windows.Forms;

namespace LafyMusic
{
    static class Programa
    {
        static string AcharNavegador()
        {
            string pf86 = Environment.GetEnvironmentVariable("ProgramFiles(x86)");
            string pf = Environment.GetEnvironmentVariable("ProgramFiles");
            string la = Environment.GetEnvironmentVariable("LOCALAPPDATA");
            List<string> c = new List<string>();
            if (!string.IsNullOrEmpty(pf86)) c.Add(Path.Combine(pf86, @"Microsoft\Edge\Application\msedge.exe"));
            if (!string.IsNullOrEmpty(pf)) c.Add(Path.Combine(pf, @"Microsoft\Edge\Application\msedge.exe"));
            if (!string.IsNullOrEmpty(pf)) c.Add(Path.Combine(pf, @"Google\Chrome\Application\chrome.exe"));
            if (!string.IsNullOrEmpty(pf86)) c.Add(Path.Combine(pf86, @"Google\Chrome\Application\chrome.exe"));
            if (!string.IsNullOrEmpty(la)) c.Add(Path.Combine(la, @"Google\Chrome\Application\chrome.exe"));
            foreach (string x in c) if (File.Exists(x)) return x;
            return null;
        }

        static void Registrar(List<string> linhas)
        {
            try { File.WriteAllLines(Path.Combine(Path.GetTempPath(), "lafy-instalador.log"), linhas.ToArray()); } catch { }
        }

        // fecha a janela que o proprio app abriu (so o processo e os filhos dele, pelo numero exato)
        static void FecharJanela(Process p)
        {
            try
            {
                if (p != null && !p.HasExited)
                {
                    ProcessStartInfo t = new ProcessStartInfo("taskkill", "/PID " + p.Id + " /T /F");
                    t.CreateNoWindow = true; t.UseShellExecute = false;
                    Process k = Process.Start(t);
                    if (k != null) k.WaitForExit(4000);
                }
            }
            catch { }
        }

        [STAThread]
        static int Main(string[] args)
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            try
            {
                // instalacao sem tela: LafyMusic.exe /silent "<pasta do emulador>"   (e /desinstalar "<pasta>")
                if (args.Length >= 2 && (args[0] == "/silent" || args[0] == "/desinstalar"))
                {
                    List<string> linhas = new List<string>();
                    Alvo a = Nucleo.Detectar(args[1]);
                    try
                    {
                        if (args[0] == "/silent") Nucleo.Instalar(a, new Opcoes { Atalho = false }, delegate (string s) { linhas.Add(s); });
                        else Nucleo.Desinstalar(a, delegate (string s) { linhas.Add(s); });
                        Registrar(linhas);
                        return 0;
                    }
                    catch (Exception ex) { linhas.Add("ERRO: " + ex.Message); Registrar(linhas); return 1; }
                }

                // so o servidor, sem janela (para testes): LafyMusic.exe /teste <token>
                if (args.Length >= 1 && args[0] == "/teste")
                {
                    Servidor t = new Servidor(args.Length > 1 ? args[1] : "teste");
                    ManualResetEvent parar = new ManualResetEvent(false);
                    t.AoSair = delegate () { parar.Set(); };
                    t.Iniciar();
                    File.WriteAllText(Path.Combine(Path.GetTempPath(), "lafy-teste-porta.txt"), t.Porta.ToString());
                    parar.WaitOne();
                    t.Encerrar();
                    return 0;
                }
            }
            catch (Exception ex) { MessageBox.Show(ex.Message, "Lafy Music"); return 1; }

            bool novo;
            using (Mutex m = new Mutex(true, "LafyMusic-Instancia-Unica", out novo))
            {
                if (!novo) { MessageBox.Show("O Lafy Music ja esta aberto.", "Lafy Music"); return 0; }

                Servidor srv;
                try { srv = new Servidor(null); }
                catch (Exception ex) { MessageBox.Show(ex.Message, "Lafy Music"); return 1; }
                ManualResetEvent fim = new ManualResetEvent(false);
                srv.AoSair = delegate () { fim.Set(); };
                srv.Iniciar();

                bool abriuJanela = false;
                string nav = AcharNavegador();
                if (nav != null)
                {
                    try
                    {
                        string perfil = Path.Combine(Nucleo.PastaApp(), "janela");
                        Directory.CreateDirectory(perfil);
                        ProcessStartInfo psi = new ProcessStartInfo(nav,
                            "--app=" + srv.Url + " --window-size=1140,900 --user-data-dir=\"" + perfil + "\" --no-first-run --no-default-browser-check");
                        psi.UseShellExecute = false;
                        Process p = Process.Start(psi);
                        DateTime t0 = DateTime.Now;
                        while (!fim.WaitOne(400)) { if (p.HasExited) break; }
                        abriuJanela = !fim.WaitOne(0) ? (DateTime.Now - t0).TotalSeconds > 4 : true;
                        if (fim.WaitOne(0) || abriuJanela) { FecharJanela(p); srv.Encerrar(); return 0; }
                    }
                    catch { }
                }

                // sem Edge/Chrome (ou ele fechou na hora): abre no navegador padrao e fica uma janelinha de controle
                try { Process.Start(srv.Url); } catch { }
                using (Form f = new Form())
                {
                    f.Text = "Lafy Music"; f.ClientSize = new Size(420, 150); f.StartPosition = FormStartPosition.CenterScreen;
                    f.FormBorderStyle = FormBorderStyle.FixedDialog; f.MaximizeBox = false;
                    f.BackColor = Color.FromArgb(13, 15, 22); f.ForeColor = Color.White; f.Font = new Font("Segoe UI", 10f);
                    f.Controls.Add(new Label { Text = "O Lafy Music esta aberto no seu navegador.\r\nFeche esta janela para encerrar.", Location = new Point(20, 20), Size = new Size(380, 50) });
                    Button b1 = new Button { Text = "Abrir de novo", Location = new Point(20, 90), Size = new Size(170, 34), FlatStyle = FlatStyle.Flat, BackColor = Color.FromArgb(47, 128, 255) };
                    b1.Click += delegate (object s, EventArgs e) { try { Process.Start(srv.Url); } catch { } };
                    Button b2 = new Button { Text = "Fechar", Location = new Point(230, 90), Size = new Size(170, 34), FlatStyle = FlatStyle.Flat, BackColor = Color.FromArgb(20, 23, 34) };
                    b2.Click += delegate (object s, EventArgs e) { f.Close(); };
                    f.Controls.Add(b1); f.Controls.Add(b2);
                    srv.AoSair = delegate () { try { f.BeginInvoke(new Action(f.Close)); } catch { } };
                    try { using (Stream s = Nucleo.Recurso("lafy.ico")) f.Icon = new Icon(s); } catch { }
                    Application.Run(f);
                }
                srv.Encerrar();
                return 0;
            }
        }
    }
}
