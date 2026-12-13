// Lafy Music - servidor local (so em 127.0.0.1, com token por sessao). A interface (ui.html) fala com ele.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Forms;

namespace LafyMusic
{
    public class Servidor
    {
        public int Porta;
        public string Token;
        public volatile bool Parou;
        public Action AoSair;
        HttpListener ouvinte;
        static readonly JavaScriptSerializer Js = new JavaScriptSerializer { MaxJsonLength = int.MaxValue };
        static readonly UTF8Encoding Utf8 = new UTF8Encoding(false);
        static readonly string[] Cabecalho = {
            "# Lafy Music - links do YouTube / YouTube Music",
            "#",
            "# Um link por linha: playlist, album ou video. Para dar um nome: Nome=link",
            "# Linhas que comecam com # sao ignoradas. Linhas \"#OFF\" sao links desligados (use o Lafy Music para ligar de novo)."
        };

        public Servidor(string token)
        {
            Token = string.IsNullOrEmpty(token) ? Guid.NewGuid().ToString("N") : token;
            for (int p = 47820; p <= 47860; p++)
            {
                try
                {
                    HttpListener o = new HttpListener();
                    o.Prefixes.Add("http://127.0.0.1:" + p + "/");
                    o.Start();
                    ouvinte = o; Porta = p; break;
                }
                catch { }
            }
            if (ouvinte == null) throw new InvalidOperationException("Não consegui abrir uma porta local.");
        }

        public string Url { get { return "http://127.0.0.1:" + Porta + "/?t=" + Token; } }

        public void Iniciar()
        {
            Thread t = new Thread(Laco);
            t.IsBackground = true;
            t.Start();
        }

        public void Encerrar()
        {
            Parou = true;
            try { ouvinte.Stop(); } catch { }
        }

        void Laco()
        {
            while (!Parou && ouvinte.IsListening)
            {
                HttpListenerContext ctx;
                try { ctx = ouvinte.GetContext(); } catch { break; }
                ThreadPool.QueueUserWorkItem(delegate { Tratar(ctx); });
            }
        }

        // ---------- utilitarios de JSON ----------
        static void Enviar(HttpListenerContext ctx, object obj, int status)
        {
            byte[] b = Utf8.GetBytes(Js.Serialize(obj));
            ctx.Response.StatusCode = status;
            ctx.Response.ContentType = "application/json; charset=utf-8";
            ctx.Response.OutputStream.Write(b, 0, b.Length);
            ctx.Response.Close();
        }

        static Dictionary<string, object> Corpo(HttpListenerRequest r)
        {
            using (StreamReader sr = new StreamReader(r.InputStream, Utf8))
            {
                string t = sr.ReadToEnd();
                if (t.Length == 0) return new Dictionary<string, object>();
                return Js.DeserializeObject(t) as Dictionary<string, object> ?? new Dictionary<string, object>();
            }
        }

        static string S(Dictionary<string, object> d, string k)
        {
            object v;
            return d.TryGetValue(k, out v) && v != null ? v.ToString() : "";
        }

        static bool B(Dictionary<string, object> d, string k, bool padrao)
        {
            object v;
            if (!d.TryGetValue(k, out v) || v == null) return padrao;
            if (v is bool) return (bool)v;
            string s = v.ToString().ToLowerInvariant();
            return !(s == "false" || s == "0" || s == "");
        }

        static List<Dictionary<string, object>> Lista(Dictionary<string, object> d, string k)
        {
            List<Dictionary<string, object>> r = new List<Dictionary<string, object>>();
            object v;
            if (d.TryGetValue(k, out v) && v is IEnumerable)
                foreach (object o in (IEnumerable)v)
                {
                    Dictionary<string, object> x = o as Dictionary<string, object>;
                    if (x != null) r.Add(x);
                }
            return r;
        }

        // ---------- youtube.txt ----------
        static string TipoLink(string u)
        {
            if (Regex.IsMatch(u, "list=")) return "Playlist";
            if (Regex.IsMatch(u, @"music\.youtube\.com/(browse|album)")) return "Album";
            if (Regex.IsMatch(u, @"youtu\.be/|watch\?v=|/shorts/")) return "Video";
            if (Regex.IsMatch(u, @"youtube\.com|youtu\.be")) return "YouTube";
            return "Outro";
        }

        static void LerYoutube(string arq, List<Dictionary<string, object>> itens, List<string> cab)
        {
            if (!File.Exists(arq)) return;
            foreach (string l in File.ReadAllLines(arq))
            {
                string t = l.Trim();
                if (t.Length == 0) continue;
                bool ligado = true;
                Match off = Regex.Match(t, @"^#OFF\s+(.*)$");
                if (off.Success) { ligado = false; t = off.Groups[1].Value.Trim(); }
                else if (t.StartsWith("#")) { if (itens.Count == 0) cab.Add(l); continue; }
                string nome = "", url = t;
                Match m = Regex.Match(t, @"^([^=]+?)\s*=\s*(https?://.+)$");
                if (m.Success && !m.Groups[1].Value.Contains("://")) { nome = m.Groups[1].Value.Trim(); url = m.Groups[2].Value.Trim(); }
                Dictionary<string, object> it = new Dictionary<string, object>();
                it["nome"] = nome; it["url"] = url; it["ligado"] = ligado; it["tipo"] = TipoLink(url);
                itens.Add(it);
            }
        }

        static void GravarYoutube(string arq, List<Dictionary<string, object>> itens)
        {
            List<Dictionary<string, object>> velhos = new List<Dictionary<string, object>>();
            List<string> cab = new List<string>();
            LerYoutube(arq, velhos, cab);
            List<string> saida = new List<string>();
            saida.AddRange(cab.Count > 0 ? cab.ToArray() : Cabecalho);
            saida.Add("");
            foreach (Dictionary<string, object> i in itens)
            {
                string u = S(i, "url").Trim();
                if (u.Length == 0) continue;
                string n = Regex.Replace(S(i, "nome").Trim(), @"[=\r\n]", " ");
                string l = n.Length > 0 ? n + "=" + u : u;
                if (!B(i, "ligado", true)) l = "#OFF " + l;
                saida.Add(l);
            }
            if (File.Exists(arq) && !File.Exists(arq + ".bak")) File.Copy(arq, arq + ".bak");
            Directory.CreateDirectory(Path.GetDirectoryName(arq));
            File.WriteAllLines(arq, saida.ToArray(), Utf8);
        }

        // chave no radio.ini e o padrao do plugin
        static readonly string[][] Atalhos = new string[][] {
            new string[] { "key_toggle", "F8" }, new string[] { "key_pause", "PAUSE" },
            new string[] { "key_next_track", "END" }, new string[] { "key_prev_track", "HOME" },
            new string[] { "key_vol_up", "]" }, new string[] { "key_vol_down", "[" },
            new string[] { "key_next_source", "PGDN" }, new string[] { "key_prev_source", "PGUP" },
            new string[] { "key_shuffle", "" } };

        // ---------- estado ----------
        static bool Bool(string v, bool padrao) { return string.IsNullOrEmpty(v) ? padrao : v != "0"; }

        Dictionary<string, object> Estado()
        {
            Dictionary<string, object> e = new Dictionary<string, object>();
            Alvo a = Nucleo.LerConfig();
            bool instalado = a != null && File.Exists(Path.Combine(a.PluginsDir, "vise-luau.asi"));
            e["versao"] = Nucleo.Versao;
            e["jogoAberto"] = Nucleo.JogoAberto();
            e["instalado"] = instalado;
            e["youtube"] = new object[0]; e["musicas"] = new object[0];
            e["fontes"] = new Dictionary<string, object> { { "spotify", true }, { "apple", true }, { "inicial", "" } };
            e["ajustes"] = new Dictionary<string, object> { { "estacao", "Lafy Music" }, { "volume", 90 }, { "aleatorio", true } };
            if (!instalado) return e;
            string d = a.DadosDir;
            e["pasta"] = d; e["emulador"] = a.Emulador ?? ""; e["viseDir"] = a.ViseDir;
            List<Dictionary<string, object>> yt = new List<Dictionary<string, object>>();
            LerYoutube(Path.Combine(d, "youtube.txt"), yt, new List<string>());
            e["youtube"] = yt.ToArray();
            List<object> mus = new List<object>();
            string md = Path.Combine(d, "music");
            if (Directory.Exists(md))
            {
                try
                {
                    foreach (string f in Directory.GetFiles(md, "*", SearchOption.AllDirectories).Take(500))
                    {
                        if (!Regex.IsMatch(f, @"\.(mp3|flac|wav|ogg|m4a|opus|aac|wma)$", RegexOptions.IgnoreCase)) continue;
                        Dictionary<string, object> m = new Dictionary<string, object>();
                        m["nome"] = Path.GetFileName(f); m["mb"] = Math.Round(new FileInfo(f).Length / 1048576.0, 1);
                        mus.Add(m);
                    }
                }
                catch { }
            }
            e["musicas"] = mus.ToArray();
            string ini = Path.Combine(d, "radio.ini"), st = Path.Combine(d, "state.ini");
            Dictionary<string, object> fo = new Dictionary<string, object>();
            fo["spotify"] = Bool(Nucleo.IniVal(ini, "spotify", ""), true);
            fo["apple"] = Bool(Nucleo.IniVal(ini, "apple_music", ""), true);
            fo["inicial"] = Nucleo.IniVal(st, "custom_source", "");
            e["fontes"] = fo;
            int vol; if (!int.TryParse(Nucleo.IniVal(ini, "volume", "90"), out vol)) vol = 90;
            Dictionary<string, object> aj = new Dictionary<string, object>();
            aj["estacao"] = Nucleo.IniVal(ini, "station_name", "Lafy Music"); aj["volume"] = vol; aj["aleatorio"] = Bool(Nucleo.IniVal(ini, "shuffle", ""), true);
            e["ajustes"] = aj;
            Dictionary<string, object> tc = new Dictionary<string, object>();
            foreach (string[] k in Atalhos) tc[k[0]] = Nucleo.IniVal(ini, k[0], k[1]);
            tc["numpad"] = Bool(Nucleo.IniVal(ini, "numpad", ""), true);
            e["atalhos"] = tc;
            e["pluginDesatualizado"] = Nucleo.PluginDesatualizado(a);
            return e;
        }

        void AplicarFontes(string dados, Dictionary<string, object> c)
        {
            string ini = Path.Combine(dados, "radio.ini");
            if (c.ContainsKey("spotify")) Nucleo.GravarIni(ini, "spotify", B(c, "spotify", true) ? "1" : "0");
            if (c.ContainsKey("apple")) Nucleo.GravarIni(ini, "apple_music", B(c, "apple", true) ? "1" : "0");
            if (c.ContainsKey("inicial") && c["inicial"] != null)
            {
                string st = Path.Combine(dados, "state.ini");
                if (!File.Exists(st)) File.WriteAllText(st, "; jogo Custom Radio state (written by the plugin)\r\nlast_custom=1\r\ncustom_station=-1\r\ncustom_source=\r\n", Utf8);
                Nucleo.GravarIni(st, "custom_source", S(c, "inicial"));
                Nucleo.GravarIni(st, "custom_station", "-1");
            }
        }

        static string EscolherPasta()
        {
            string r = "";
            Thread t = new Thread(delegate ()
            {
                using (Form f = new Form())
                {
                    f.TopMost = true; f.ShowInTaskbar = false; f.StartPosition = FormStartPosition.CenterScreen; f.Size = new Size(1, 1);
                    f.Show();
                    using (FolderBrowserDialog d = new FolderBrowserDialog())
                    {
                        d.Description = "Escolha a pasta do seu emulador (Larp, Vodka, Nerr, MiniXS...)";
                        if (d.ShowDialog(f) == DialogResult.OK) r = d.SelectedPath;
                    }
                }
            });
            t.SetApartmentState(ApartmentState.STA);
            t.Start(); t.Join();
            return r;
        }

        static string BuscarNome(string url)
        {
            try
            {
                ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072;
                HttpWebRequest rq = (HttpWebRequest)WebRequest.Create("https://www.youtube.com/oembed?format=json&url=" + Uri.EscapeDataString(url));
                rq.Timeout = 8000; rq.UserAgent = "LafyMusic";
                using (WebResponse rs = rq.GetResponse())
                using (StreamReader sr = new StreamReader(rs.GetResponseStream(), Utf8))
                {
                    Dictionary<string, object> j = Js.DeserializeObject(sr.ReadToEnd()) as Dictionary<string, object>;
                    return j != null ? S(j, "title") : "";
                }
            }
            catch { return ""; }
        }

        // ---------- novidades (avisos do projeto) ----------
        // O app le uma lista publica no GitHub. Nada do seu computador e enviado; so um pedido comum de pagina.
        const string FeedUrl = "https://raw.githubusercontent.com/dukezaummm/Lafy-Music/main/novidades.json";

        const string PrefixoOficial = "https://github.com/dukezaummm/Lafy-Music/releases/download/";
        // So para teste: LAFY_TESTE_FEED=http://127.0.0.1:porta/... faz o programa usar uma lista e um download locais.
        static string Teste() { string v = Environment.GetEnvironmentVariable("LAFY_TESTE_FEED"); return v != null && v.StartsWith("http://127.0.0.1:") ? v : null; }
        static string PrefixoDownload { get { string t = Teste(); return t != null ? "http://127.0.0.1:" : PrefixoOficial; } }
        static Dictionary<string, object> Atualizacao;   // ultima atualizacao anunciada (so se for mais nova que esta versao)

        static bool VersaoMaior(string a, string b)
        {
            string[] x = (a ?? "").Split('.'), y = (b ?? "").Split('.');
            for (int i = 0; i < 4; i++)
            {
                int p = 0, q = 0;
                if (i < x.Length) int.TryParse(x[i], out p);
                if (i < y.Length) int.TryParse(y[i], out q);
                if (p != q) return p > q;
            }
            return false;
        }

        static Dictionary<string, object> Novidades()
        {
            Dictionary<string, object> r = new Dictionary<string, object>();
            r["itens"] = new object[0];
            r["ligado"] = !File.Exists(Path.Combine(Nucleo.PastaApp(), "sem-novidades.txt"));
            Atualizacao = null;
            if ((bool)r["ligado"])
            {
                try
                {
                    ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072;
                    HttpWebRequest rq = (HttpWebRequest)WebRequest.Create(Teste() ?? FeedUrl);
                    rq.Timeout = 6000; rq.UserAgent = "LafyMusic/" + Nucleo.Versao;
                    using (WebResponse rs = rq.GetResponse())
                    using (StreamReader sr = new StreamReader(rs.GetResponseStream(), Utf8))
                    {
                        Dictionary<string, object> j = Js.DeserializeObject(sr.ReadToEnd()) as Dictionary<string, object>;
                        if (j != null)
                        {
                            if (j.ContainsKey("itens")) r["itens"] = j["itens"];
                            if (j.ContainsKey("launcher")) r["launcher"] = j["launcher"];
                            Dictionary<string, object> at = j.ContainsKey("atualizacao") ? j["atualizacao"] as Dictionary<string, object> : null;
                            if (at != null && VersaoMaior(S(at, "versao"), Nucleo.Versao) && S(at, "url").StartsWith(PrefixoDownload) && S(at, "sha256").Length == 64)
                            {
                                Atualizacao = at; r["atualizacao"] = at;
                            }
                        }
                    }
                }
                catch { }
            }
            return r;
        }

        // Baixa a versao nova, confere o hash, troca este arquivo e abre de novo.
        void Atualizar(HttpListenerContext ctx)
        {
            Dictionary<string, object> at = Atualizacao;
            if (at == null) { Enviar(ctx, new { erro = "Nenhuma atualização disponível agora." }, 400); return; }
            string url = S(at, "url"), sha = S(at, "sha256").ToLowerInvariant();
            if (!url.StartsWith(PrefixoDownload) || sha.Length != 64) { Enviar(ctx, new { erro = "Atualização sem verificação. Baixe pelo GitHub." }, 400); return; }
            string atual = System.Reflection.Assembly.GetExecutingAssembly().Location;
            Directory.CreateDirectory(Nucleo.PastaApp());
            string novo = Path.Combine(Nucleo.PastaApp(), "Lafy-Music-novo.exe");
            try
            {
                ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072;
                HttpWebRequest rq = (HttpWebRequest)WebRequest.Create(url);
                rq.Timeout = 30000; rq.ReadWriteTimeout = 30000; rq.UserAgent = "LafyMusic/" + Nucleo.Versao; rq.AllowAutoRedirect = true;
                using (WebResponse rs = rq.GetResponse())
                using (Stream en = rs.GetResponseStream())
                using (FileStream sa = File.Create(novo)) { byte[] buf = new byte[81920]; int n; while ((n = en.Read(buf, 0, buf.Length)) > 0) sa.Write(buf, 0, n); }
                byte[] dadosExe = File.ReadAllBytes(novo);
                string hash;
                using (System.Security.Cryptography.SHA256 h = System.Security.Cryptography.SHA256.Create())
                    hash = BitConverter.ToString(h.ComputeHash(dadosExe)).Replace("-", "").ToLowerInvariant();
                if (dadosExe.Length < 1000000 || dadosExe[0] != 0x4D || dadosExe[1] != 0x5A || hash != sha)
                {
                    File.Delete(novo);
                    Enviar(ctx, new { erro = "O arquivo baixado não passou na verificação. Nada foi alterado." }, 400); return;
                }
            }
            catch (Exception ex)
            {
                try { if (File.Exists(novo)) File.Delete(novo); } catch { }
                Enviar(ctx, new { erro = "Não consegui baixar: " + ex.Message }, 400); return;
            }
            string bat = Path.Combine(Nucleo.PastaApp(), "atualizar.bat");
            string txt = "@echo off\r\nchcp 65001 >nul\r\nset n=0\r\n:t\r\nping -n 2 127.0.0.1 >nul\r\nset /a n+=1\r\nmove /y \"" + novo + "\" \"" + atual + "\" >nul 2>&1\r\nif errorlevel 1 if %n% lss 25 goto t\r\nstart \"\" \"" + atual + "\"\r\ndel \"%~f0\"\r\n";
            File.WriteAllText(bat, txt, new UTF8Encoding(false));
            System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo("cmd.exe", "/c \"" + bat + "\"");
            psi.CreateNoWindow = true; psi.UseShellExecute = false; psi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
            System.Diagnostics.Process.Start(psi);
            Enviar(ctx, new { ok = true, versao = S(at, "versao") }, 200);
            if (AoSair != null) AoSair();
        }

        // ---------- requisicoes ----------
        void Tratar(HttpListenerContext ctx)
        {
            try
            {
                HttpListenerRequest req = ctx.Request;
                string path = req.Url.AbsolutePath;
                if (req.Url.Host != "127.0.0.1") { Enviar(ctx, new { erro = "host" }, 403); return; }
                if (!path.StartsWith("/api/"))
                {
                    byte[] b = null; string ct = "text/html; charset=utf-8";
                    if (path == "/") b = Nucleo.RecursoBytes("ui.html");
                    else if (path == "/lafy.png") { b = Nucleo.RecursoBytes("lafy.png"); ct = "image/png"; }
                    if (b == null) { ctx.Response.StatusCode = 404; ctx.Response.Close(); return; }
                    ctx.Response.ContentType = ct;
                    ctx.Response.OutputStream.Write(b, 0, b.Length);
                    ctx.Response.Close();
                    return;
                }
                if (req.Headers["X-Lafy-Token"] != Token) { Enviar(ctx, new { erro = "sem permissao" }, 403); return; }
                Rota(ctx, req, path);
            }
            catch (Exception ex)
            {
                try { Enviar(ctx, new { erro = ex.Message }, 500); } catch { }
            }
        }

        void Rota(HttpListenerContext ctx, HttpListenerRequest req, string path)
        {
            Alvo a = Nucleo.LerConfig();
            string dados = a != null ? a.DadosDir : null;
            switch (path)
            {
                case "/api/estado":
                    Enviar(ctx, Estado(), 200); return;
                case "/api/escolher-pasta":
                    Enviar(ctx, new { pasta = EscolherPasta() }, 200); return;
                case "/api/procurar":
                    Enviar(ctx, new { achados = Nucleo.Procurar().ToArray() }, 200); return;
                case "/api/detectar":
                    {
                        Alvo x = Nucleo.Detectar(S(Corpo(req), "pasta"));
                        Dictionary<string, object> r = new Dictionary<string, object>();
                        r["temVise"] = x.TemVise; r["emulador"] = x.Emulador ?? ""; r["viseDir"] = x.ViseDir ?? "";
                        r["varios"] = x.Varios.ToArray(); r["lafyInstalado"] = x.LafyInstalado; r["temOutroPlugin"] = x.TemOutroPlugin; r["aviso"] = x.Aviso ?? "";
                        Enviar(ctx, r, 200); return;
                    }
                case "/api/instalar":
                    {
                        Dictionary<string, object> c = Corpo(req);
                        Alvo x = Nucleo.Detectar(S(c, "pasta"));
                        if (!x.TemVise) { Enviar(ctx, new { erro = x.Aviso }, 400); return; }
                        List<string> log = new List<string>();
                        Opcoes o = new Opcoes { Overlay = B(c, "overlay", true), Backup = B(c, "backup", true), Visual = B(c, "visual", true), Atalho = B(c, "atalho", true) };
                        try { Nucleo.Instalar(x, o, delegate (string s) { log.Add(s); }); }
                        catch (UnauthorizedAccessException) { Enviar(ctx, new { erro = "Sem permissão para gravar nessa pasta. Feche o programa e abra o Lafy Music com o botão direito > Executar como administrador." }, 400); return; }
                        catch (Exception ex) { Enviar(ctx, new { erro = ex.Message }, 400); return; }
                        List<Dictionary<string, object>> links = Lista(c, "links");
                        if (links.Count > 0) { GravarYoutube(Path.Combine(x.DadosDir, "youtube.txt"), links); log.Add(links.Count + " link(s) do YouTube salvo(s)."); }
                        AplicarFontes(x.DadosDir, c);
                        Dictionary<string, object> r = Estado(); r["log"] = log.ToArray();
                        Enviar(ctx, r, 200); return;
                    }
                case "/api/desinstalar":
                    {
                        if (a == null) { Enviar(ctx, new { erro = "O Lafy não está instalado." }, 400); return; }
                        List<string> log = new List<string>();
                        try { Nucleo.Desinstalar(a, delegate (string s) { log.Add(s); }); }
                        catch (Exception ex) { Enviar(ctx, new { erro = ex.Message }, 400); return; }
                        Dictionary<string, object> r = Estado(); r["log"] = log.ToArray();
                        Enviar(ctx, r, 200); return;
                    }
                case "/api/nome":
                    {
                        string n = BuscarNome(req.QueryString["url"] ?? "");
                        if (n.Length > 0) Enviar(ctx, new { nome = n }, 200);
                        else Enviar(ctx, new { nome = "", aviso = "Não consegui descobrir o nome. Pode digitar." }, 200);
                        return;
                    }
                case "/api/novidades":
                    Enviar(ctx, Novidades(), 200); return;
                case "/api/atualizar":
                    Atualizar(ctx); return;
                case "/api/avisos":
                    {
                        string flag = Path.Combine(Nucleo.PastaApp(), "sem-novidades.txt");
                        Dictionary<string, object> c = Corpo(req);
                        Directory.CreateDirectory(Nucleo.PastaApp());
                        if (B(c, "ligado", true)) { if (File.Exists(flag)) File.Delete(flag); } else File.WriteAllText(flag, "1");
                        Enviar(ctx, new { ligado = !File.Exists(flag) }, 200); return;
                    }
                case "/api/sair":
                    Enviar(ctx, new { ok = true }, 200);
                    if (AoSair != null) AoSair();
                    return;
            }
            if (dados == null) { Enviar(ctx, new { erro = "O Lafy ainda não foi instalado." }, 400); return; }
            Dictionary<string, object> b = Corpo(req);
            switch (path)
            {
                case "/api/youtube":
                    GravarYoutube(Path.Combine(dados, "youtube.txt"), Lista(b, "itens"));
                    Enviar(ctx, Estado(), 200); return;
                case "/api/fontes":
                    AplicarFontes(dados, b);
                    Enviar(ctx, Estado(), 200); return;
                case "/api/ajustes":
                    {
                        string ini = Path.Combine(dados, "radio.ini");
                        if (S(b, "estacao").Length > 0) Nucleo.GravarIni(ini, "station_name", Regex.Replace(S(b, "estacao"), @"[\r\n]", " "));
                        if (b.ContainsKey("volume")) { int v; if (int.TryParse(S(b, "volume"), out v)) Nucleo.GravarIni(ini, "volume", Math.Max(0, Math.Min(100, v)).ToString()); }
                        if (b.ContainsKey("aleatorio")) Nucleo.GravarIni(ini, "shuffle", B(b, "aleatorio", true) ? "1" : "0");
                        Enviar(ctx, Estado(), 200); return;
                    }
                case "/api/atalhos":
                    {
                        string ini = Path.Combine(dados, "radio.ini");
                        if (b.ContainsKey("numpad")) Nucleo.GravarIni(ini, "numpad", B(b, "numpad", true) ? "1" : "0");
                        if (B(b, "padrao", false)) foreach (string[] k in Atalhos) Nucleo.GravarIni(ini, k[0], k[1]);
                        string nome = S(b, "nome"), valor = S(b, "valor");
                        // so as chaves conhecidas, e so um codigo de tecla (0x08 a 0xFE) ou vazio
                        if (Atalhos.Any(k => k[0] == nome) && (valor.Length == 0 || Regex.IsMatch(valor, "^0x[0-9A-F]{2}$")))
                            Nucleo.GravarIni(ini, nome, valor);
                        Enviar(ctx, Estado(), 200); return;
                    }
                case "/api/abrir-pasta":
                    {
                        string alvo = B(b, "musicas", false) ? Path.Combine(dados, "music") : dados;
                        Directory.CreateDirectory(alvo);
                        System.Diagnostics.Process.Start("explorer.exe", "\"" + alvo + "\"");
                        Enviar(ctx, new { ok = true }, 200); return;
                    }
            }
            Enviar(ctx, new { erro = "desconhecido" }, 404);
        }
    }
}
