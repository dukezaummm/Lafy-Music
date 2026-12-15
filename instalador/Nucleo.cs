// Lafy Music - nucleo do instalador universal (C# 5, .NET Framework 4: compila com o csc.exe que ja vem no Windows).
// Ele procura onde o VISE esta (e o VISE quem carrega o Lafy), por isso serve para Larp, Vodka, Nerr, MiniXS e outros.
using System;
using Microsoft.Win32;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Text;

namespace LafyMusic
{
    public class Opcoes
    {
        public bool Overlay = true;
        public bool Backup = true;
        public bool Visual = true;
        public bool Atalho = true;
    }

    public class Alvo
    {
        public string Pasta;
        public string ViseDir;
        public string PluginsDir;
        public string ScriptsDir;
        public string Emulador;
        public bool LafyInstalado;
        public bool TemOutroPlugin;
        public string Aviso;
        public List<string> Varios = new List<string>();
        public bool InstalarVise;   // emulador que carrega mods mas ainda nao tem o VISE: o Lafy leva junto
        public bool TemVise { get { return ViseDir != null; } }
        public string DadosDir { get { return Path.Combine(PluginsDir, "lafy-custom-radio"); } }
    }

    public static class Nucleo
    {
        public const string Versao = "1.3.5";

        static readonly Dictionary<string, string> Exes = new Dictionary<string, string> {
            {"larp.exe","Larp"}, {"larpcity.exe","LarpCity"}, {"larpslop.exe","LARPSLOP"}, {"vesper.exe","Vesper"},
            {"victory.exe","VIctory"}, {"revictory.exe","ReVIctory"}, {"foxhound.exe","foxhound"}, {"darner.exe","darner"},
            {"oceandrive.exe","Ocean Drive"}, {"vodka.exe","Vodka"}, {"vodka-launcher.exe","Vodka"}, {"nerr.exe","Nerr"},
            {"minixs.exe","MiniXS"}, {"bandaid.exe","bandaid"}
        };

        static readonly HashSet<string> Pular = new HashSet<string> {
            "cache","data","node_modules",".git","$recycle.bin","windows","programdata","appdata","logs","shaders","pipelines",
            "music","saves","storage","system volume information","program files","program files (x86)","users"
        };

        public static Stream Recurso(string nome)
        {
            return Assembly.GetExecutingAssembly().GetManifestResourceStream(nome);
        }

        public static byte[] RecursoBytes(string nome)
        {
            using (Stream s = Recurso(nome))
            {
                if (s == null) return null;
                using (MemoryStream m = new MemoryStream()) { s.CopyTo(m); return m.ToArray(); }
            }
        }

        public static bool JogoAberto()
        {
            try { return Process.GetProcessesByName("game_scarlett_master").Length > 0; } catch { return false; }
        }

        // ---------- onde esta o VISE ----------
        public static string AchaVise(string raiz, int prof, int limite)
        {
            Queue<KeyValuePair<string, int>> fila = new Queue<KeyValuePair<string, int>>();
            fila.Enqueue(new KeyValuePair<string, int>(raiz, 0));
            int visitados = 0;
            while (fila.Count > 0)
            {
                KeyValuePair<string, int> par = fila.Dequeue();
                string d = par.Key;
                try { if (File.Exists(Path.Combine(d, "vise_core.dll"))) return d; } catch { }
                if (par.Value >= prof) continue;
                if (++visitados > limite) break;
                string[] sub;
                try { sub = Directory.GetDirectories(d); } catch { continue; }
                foreach (string s in sub)
                {
                    string n = Path.GetFileName(s).ToLowerInvariant();
                    if (Pular.Contains(n)) continue;
                    fila.Enqueue(new KeyValuePair<string, int>(s, par.Value + 1));
                }
            }
            return null;
        }

        public static List<string> AchaTodosVise(string raiz, int prof, int limite)
        {
            List<string> r = new List<string>();
            Queue<KeyValuePair<string, int>> fila = new Queue<KeyValuePair<string, int>>();
            fila.Enqueue(new KeyValuePair<string, int>(raiz, 0));
            int visitados = 0;
            while (fila.Count > 0)
            {
                KeyValuePair<string, int> par = fila.Dequeue();
                string d = par.Key;
                try { if (File.Exists(Path.Combine(d, "vise_core.dll"))) { r.Add(d); continue; } } catch { }
                if (par.Value >= prof) continue;
                if (++visitados > limite) break;
                string[] sub;
                try { sub = Directory.GetDirectories(d); } catch { continue; }
                foreach (string s in sub)
                {
                    string nm = Path.GetFileName(s).ToLowerInvariant();
                    if (Pular.Contains(nm)) continue;
                    fila.Enqueue(new KeyValuePair<string, int>(s, par.Value + 1));
                }
            }
            return r;
        }

        public static string IniVal(string ini, string chave, string padrao)
        {
            try
            {
                if (!File.Exists(ini)) return padrao;
                foreach (string l in File.ReadAllLines(ini))
                {
                    string t = l.Trim();
                    if (t.StartsWith(";") || t.StartsWith("#")) continue;
                    int i = t.IndexOf('=');
                    if (i < 0) continue;
                    if (string.Equals(t.Substring(0, i).Trim(), chave, StringComparison.OrdinalIgnoreCase))
                    {
                        string v = t.Substring(i + 1).Trim().Trim('\'', '"');
                        return v.Length > 0 ? v : padrao;
                    }
                }
            }
            catch { }
            return padrao;
        }

        public static void GravarIni(string arq, string chave, string valor)
        {
            List<string> linhas = new List<string>();
            if (File.Exists(arq)) linhas.AddRange(File.ReadAllLines(arq));
            bool feito = false;
            for (int i = 0; i < linhas.Count; i++)
            {
                string t = linhas[i].TrimStart();
                if (t.StartsWith(";") || t.StartsWith("#")) continue;
                int k = t.IndexOf('=');
                if (k > 0 && string.Equals(t.Substring(0, k).Trim(), chave, StringComparison.OrdinalIgnoreCase)) { linhas[i] = chave + "=" + valor; feito = true; break; }
            }
            if (!feito) linhas.Add(chave + "=" + valor);
            File.WriteAllLines(arq, linhas.ToArray(), new UTF8Encoding(false));
        }

        static string NomeEmulador(params string[] dirs)
        {
            foreach (string d in dirs)
            {
                if (string.IsNullOrEmpty(d) || !Directory.Exists(d)) continue;
                foreach (string sub in new string[] { d, Path.Combine(d, "bin") })
                {
                    try
                    {
                        if (!Directory.Exists(sub)) continue;
                        foreach (string f in Directory.GetFiles(sub, "*.exe"))
                        {
                            string n;
                            if (Exes.TryGetValue(Path.GetFileName(f).ToLowerInvariant(), out n)) return n;
                        }
                    }
                    catch { }
                }
            }
            return null;
        }

        static bool ArquivoTem(string caminho, string texto)
        {
            try
            {
                byte[] a = File.ReadAllBytes(caminho), b = Encoding.ASCII.GetBytes(texto);
                for (int i = 0; i + b.Length <= a.Length; i++)
                {
                    int j = 0;
                    while (j < b.Length && a[i + j] == b[j]) j++;
                    if (j == b.Length) return true;
                }
            }
            catch { }
            return false;
        }

        // ---------- ShieldSix: carrega mods sozinho, mas nao traz o VISE ----------
        // A raiz do jogo e sempre <pasta do shieldsix.exe>\game, instalado onde for.
        static bool EhShieldSix(string p)
        {
            try
            {
                if (string.IsNullOrEmpty(p) || !File.Exists(Path.Combine(p, "bin", "larp.exe"))) return false;
                if (File.Exists(Path.Combine(p, "SHIELDSIX-PAYLOAD.json"))) return true;
                // copia ou build sem o registro do pacote: vale pela pasta de cima ser a do ShieldSix
                string pai = Path.GetDirectoryName(p);
                return Path.GetFileName(p).Equals("game", StringComparison.OrdinalIgnoreCase) && !string.IsNullOrEmpty(pai)
                    && (File.Exists(Path.Combine(pai, "shieldsix.exe")) || TemShield(pai));
            }
            catch { return false; }
        }

        static bool TemShield(string p)
        {
            return (Path.GetFileName(p) ?? "").IndexOf("shield", StringComparison.OrdinalIgnoreCase) >= 0;
        }

        static IEnumerable<string> PastasDoLauncher()
        {
            yield return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ShieldSix");
            // instalado em outra pasta: o instalador anota onde
            foreach (RegistryKey raiz in new RegistryKey[] { Registry.CurrentUser, Registry.LocalMachine })
            {
                string dir = null;
                try
                {
                    using (RegistryKey k = raiz.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Uninstall\ShieldSix"))
                        if (k != null) dir = k.GetValue("InstallLocation") as string;
                }
                catch { }
                if (!string.IsNullOrEmpty(dir)) yield return dir.Trim().Trim('"').TrimEnd('\\');
            }
            // aberto agora, de qualquer lugar
            foreach (Process pr in Process.GetProcessesByName("shieldsix"))
            {
                string dir = null;
                try { dir = Path.GetDirectoryName(pr.MainModule.FileName); } catch { }
                if (dir != null) yield return dir;
            }
        }

        public static string ShieldSixInstalado()
        {
            foreach (string d in PastasDoLauncher())
            {
                string g = Path.Combine(d, "game");
                if (EhShieldSix(g)) return g;
            }
            return null;
        }

        static string ShieldSixDentro(string raiz, int prof, int limite)
        {
            Queue<KeyValuePair<string, int>> fila = new Queue<KeyValuePair<string, int>>();
            fila.Enqueue(new KeyValuePair<string, int>(raiz, 0));
            int visitados = 0;
            while (fila.Count > 0)
            {
                KeyValuePair<string, int> par = fila.Dequeue();
                if (EhShieldSix(par.Key)) return par.Key;
                if (par.Value >= prof) continue;
                if (++visitados > limite) break;
                string[] sub;
                try { sub = Directory.GetDirectories(par.Key); } catch { continue; }
                foreach (string s in sub)
                    if (!Pular.Contains(Path.GetFileName(s).ToLowerInvariant())) fila.Enqueue(new KeyValuePair<string, int>(s, par.Value + 1));
            }
            return null;
        }

        // aceita a pasta do jogo, a do launcher, uma de dentro (mods, bin) ou uma que tenha o ShieldSix dentro
        static string PastaShieldSix(string p, bool procurarDentro)
        {
            if (EhShieldSix(Path.Combine(p, "game"))) return Path.Combine(p, "game");
            string acima = p;
            for (int i = 0; i < 3 && !string.IsNullOrEmpty(acima); i++, acima = Path.GetDirectoryName(acima))
                if (EhShieldSix(acima)) return acima;
            if (procurarDentro)
            {
                string dentro = ShieldSixDentro(p, 3, 3000);
                if (dentro != null) return dentro;
            }
            if (TemShield(p) || File.Exists(Path.Combine(p, "shieldsix.exe"))) return ShieldSixInstalado();
            return null;
        }

        public static Alvo Detectar(string entrada)
        {
            Alvo a = new Alvo();
            string p = (entrada ?? "").Trim().Trim('"').TrimEnd('\\');
            if (p.Length == 0) { a.Aviso = "Escolha a pasta do seu emulador."; return a; }
            if (File.Exists(p)) p = Path.GetDirectoryName(p);
            a.Pasta = p;
            if (!Directory.Exists(p)) { a.Aviso = "Essa pasta não existe."; return a; }

            string vise = null;
            string vm = Path.Combine(p, "vicemods", "plugins", "vicemods", "vise-menu", "vise");
            if (Directory.Exists(Path.Combine(vm, "plugins"))) vise = vm;
            if (vise == null)
            {
                List<string> todos = AchaTodosVise(p, 3, 5000);
                if (todos.Count > 1)
                {
                    a.Varios = todos;
                    a.Aviso = "Encontrei mais de um emulador dentro dessa pasta. Escolha a pasta de um deles:";
                    return a;
                }
                if (todos.Count == 1) vise = todos[0];
            }
            if (vise == null)
            {
                string pai = Path.GetDirectoryName(p);
                if (!string.IsNullOrEmpty(pai) && NomeEmulador(p) != null) vise = AchaVise(pai, 2, 2000);
            }
            // so procura um ShieldSix dentro quando a pasta nao e ela mesma um emulador
            string shield = PastaShieldSix(p, vise == null && NomeEmulador(p) == null);
            if (shield != null)
            {
                string mods = Path.Combine(shield, "mods");
                a.Pasta = shield;
                a.Emulador = "ShieldSix";
                a.InstalarVise = !File.Exists(Path.Combine(mods, "vise_core.dll"));
                Completar(a, mods);
                return a;
            }
            a.Emulador = NomeEmulador(p, vise, vise != null ? Path.GetDirectoryName(vise) : null, Path.GetDirectoryName(p));
            if (vise == null && TemShield(p))
            {
                a.Aviso = "Não achei o ShieldSix nessa pasta. Abra o ShieldSix uma vez e escolha a pasta onde está o shieldsix.exe.";
                return a;
            }
            if (vise == null)
            {
                a.Aviso = "Não encontrei o VISE nessa pasta (o arquivo vise_core.dll). O Lafy precisa do VISE, que já vem no Larp. Confira se escolheu a pasta certa do emulador.";
                return a;
            }
            Completar(a, vise);
            return a;
        }

        static void Completar(Alvo a, string vise)
        {
            a.ViseDir = vise;
            string ini = Path.Combine(vise, "vise.ini");
            string pl = IniVal(ini, "plugins_dir", "plugins"), sc = IniVal(ini, "scripts_dir", "scripts");
            a.PluginsDir = Path.IsPathRooted(pl) ? pl : Path.Combine(vise, pl);
            a.ScriptsDir = Path.IsPathRooted(sc) ? sc : Path.Combine(vise, sc);
            string asi = Path.Combine(a.PluginsDir, "vise-luau.asi");
            a.LafyInstalado = File.Exists(asi) && ArquivoTem(asi, "Lafy Music");
            a.TemOutroPlugin = File.Exists(asi) && !a.LafyInstalado;
        }

        // ---------- configuracao guardada (onde o Lafy foi instalado) ----------
        static string ArqConfig()
        {
            string d = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "LafyGerenciador");
            Directory.CreateDirectory(d);
            return Path.Combine(d, "larp.txt");
        }

        public static void SalvarConfig(Alvo a)
        {
            File.WriteAllText(ArqConfig(), a.DadosDir + "\r\n" + a.ViseDir + "\r\n" + (a.Emulador ?? "") + "\r\n", new UTF8Encoding(false));
        }

        public static void LimparConfig()
        {
            try { File.Delete(ArqConfig()); } catch { }
        }

        public static Alvo LerConfig()
        {
            try
            {
                string arq = ArqConfig();
                if (!File.Exists(arq)) return null;
                string[] l = File.ReadAllLines(arq);
                if (l.Length == 0) return null;
                string dados = l[0].Trim();
                if (!Directory.Exists(dados) && !Directory.Exists(Path.GetDirectoryName(dados))) return null;
                Alvo a = new Alvo();
                string plugins = Path.GetDirectoryName(dados);
                string vise = l.Length > 1 && Directory.Exists(l[1].Trim()) ? l[1].Trim() : Path.GetDirectoryName(plugins);
                a.Pasta = vise;
                Completar(a, vise);
                a.PluginsDir = plugins;
                a.Emulador = l.Length > 2 && l[2].Trim().Length > 0 ? l[2].Trim() : null;
                return a;
            }
            catch { return null; }
        }

        // ---------- procurar emuladores no computador ----------
        public static List<string> Procurar()
        {
            List<string> achados = new List<string>();
            // o ShieldSix fica em AppData, que a varredura abaixo pula
            string ss = ShieldSixInstalado();
            if (ss != null && !File.Exists(Path.Combine(ss, "mods", "vise_core.dll"))) achados.Add(ss);
            else if (ss != null) achados.Add(Path.Combine(ss, "mods"));
            List<string> raizes = new List<string>();
            string u = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            foreach (string r in new string[] {
                Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), Path.Combine(u, "Downloads"),
                Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), Path.Combine(u, "Games") })
                if (Directory.Exists(r)) raizes.Add(r);
            foreach (DriveInfo d in DriveInfo.GetDrives())
            {
                try { if (d.DriveType == DriveType.Fixed && d.IsReady) raizes.Add(d.RootDirectory.FullName); } catch { }
            }
            HashSet<string> visto = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            DateTime limite = DateTime.Now.AddSeconds(25);
            foreach (string r in raizes)
            {
                if (DateTime.Now > limite) break;
                Queue<KeyValuePair<string, int>> fila = new Queue<KeyValuePair<string, int>>();
                fila.Enqueue(new KeyValuePair<string, int>(r, 0));
                int n = 0;
                while (fila.Count > 0 && DateTime.Now < limite && n < 30000)
                {
                    KeyValuePair<string, int> par = fila.Dequeue(); n++;
                    try { if (File.Exists(Path.Combine(par.Key, "vise_core.dll")) && visto.Add(par.Key)) achados.Add(par.Key); } catch { }
                    if (par.Value >= 4) continue;
                    string[] sub;
                    try { sub = Directory.GetDirectories(par.Key); } catch { continue; }
                    foreach (string s in sub)
                        if (!Pular.Contains(Path.GetFileName(s).ToLowerInvariant())) fila.Enqueue(new KeyValuePair<string, int>(s, par.Value + 1));
                }
            }
            return achados;
        }

        // ---------- instalacao ----------
        static void Extrair(ZipArchiveEntry e, string destino, bool sobrescrever)
        {
            if (!sobrescrever && File.Exists(destino)) return;
            Directory.CreateDirectory(Path.GetDirectoryName(destino));
            using (Stream s = e.Open())
            using (FileStream f = new FileStream(destino, FileMode.Create, FileAccess.Write))
                s.CopyTo(f);
        }

        public static string PastaApp()
        {
            return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "LafyMusic");
        }

        // true quando o plugin instalado no jogo e diferente do que vem dentro deste programa
        public static bool PluginDesatualizado(Alvo a)
        {
            try
            {
                string f = Path.Combine(a.PluginsDir, "vise-luau.asi");
                if (!File.Exists(f)) return false;
                using (Stream s = Recurso("payload.zip"))
                using (ZipArchive z = new ZipArchive(s, ZipArchiveMode.Read))
                {
                    ZipArchiveEntry e = z.GetEntry("plugin/vise-luau.asi");
                    if (e == null) return false;
                    byte[] novo;
                    using (Stream es = e.Open())
                    using (MemoryStream ms = new MemoryStream()) { es.CopyTo(ms); novo = ms.ToArray(); }
                    byte[] velho = File.ReadAllBytes(f);
                    if (novo.Length != velho.Length) return true;
                    using (System.Security.Cryptography.SHA256 h = System.Security.Cryptography.SHA256.Create())
                        return Convert.ToBase64String(h.ComputeHash(novo)) != Convert.ToBase64String(h.ComputeHash(velho));
                }
            }
            catch { return false; }
        }

        // plugins de radio de versoes anteriores: rodar junto tocaria em dobro
        static List<string> RadiosAntigas(string plugins)
        {
            List<string> r = new List<string>();
            foreach (string padrao in new string[] { "*-custom-radio.asi", "*-fm.asi" })
                r.AddRange(Directory.GetFiles(plugins, padrao));
            return r;
        }

        // quem ja usava tem musicas, links e ajustes numa pasta com outro nome: leva tudo para a nova
        static void TrazerDadosAntigos(Alvo a, Action<string> log)
        {
            if (Directory.Exists(a.DadosDir)) return;
            foreach (string padrao in new string[] { "*-custom-radio", "*-fm" })
                foreach (string velha in Directory.GetDirectories(a.PluginsDir, padrao))
                {
                    Directory.Move(velha, a.DadosDir);
                    log("Trouxe suas músicas, links e ajustes da versão anterior.");
                    return;
                }
        }

        public static void Instalar(Alvo a, Opcoes o, Action<string> log)
        {
            if (!a.TemVise) throw new InvalidOperationException(a.Aviso ?? "VISE não encontrado.");
            if (JogoAberto()) throw new InvalidOperationException("O jogo está aberto. Feche o jogo e tente de novo.");
            Directory.CreateDirectory(a.PluginsDir);
            TrazerDadosAntigos(a, log);
            Directory.CreateDirectory(a.DadosDir);
            if (a.Emulador == "ShieldSix") PrepararShieldSix(a, log);

            string asi = Path.Combine(a.PluginsDir, "vise-luau.asi");
            string bkp = asi + ".original-antes-do-lafy";
            if (o.Backup && a.TemOutroPlugin && !File.Exists(bkp))
            {
                File.Copy(asi, bkp);
                log("Guardei uma cópia do vise-luau.asi que você já tinha.");
            }
            foreach (string v in RadiosAntigas(a.PluginsDir))
            {
                string velho = Path.GetFileName(v);
                {
                    string novo = v + ".desativado-pelo-lafy";
                    if (File.Exists(novo)) File.Delete(novo);
                    File.Move(v, novo);
                    log("Desativei " + velho + " (o Lafy substitui ele; os dois juntos tocariam em dobro).");
                }
            }

            using (Stream s = Recurso("payload.zip"))
            using (ZipArchive z = new ZipArchive(s, ZipArchiveMode.Read))
            {
                foreach (ZipArchiveEntry e in z.Entries)
                {
                    if (e.Name.Length == 0) continue;
                    string n = e.FullName.Replace('\\', '/');
                    if (n == "plugin/vise-luau.asi") { Extrair(e, asi, true); log("Plugin instalado."); }
                    else if (n.StartsWith("dados/"))
                    {
                        bool config = e.Name == "radio.ini" || e.Name == "youtube.txt" || e.Name == "plex.txt";
                        Extrair(e, Path.Combine(a.DadosDir, e.Name), !config);   // suas configuracoes nunca sao trocadas
                    }
                    else if (n.StartsWith("scripts-lafy/")) Extrair(e, Path.Combine(a.ScriptsDir, "lafy", e.Name), true);
                }
            }
            Directory.CreateDirectory(Path.Combine(a.DadosDir, "music"));
            log("Dados da rádio instalados (suas configurações, músicas e links foram mantidos).");

            string radioIni = Path.Combine(a.DadosDir, "radio.ini");
            if (o.Visual && File.Exists(radioIni))
            {
                GravarIni(radioIni, "station_name", "Lafy Music");
                GravarIni(radioIni, "custom_logo", "logo.png");
                GravarIni(radioIni, "now_playing", "0");
                GravarIni(radioIni, "song_lines", "1");
                GravarIni(radioIni, "song_bar", "1");
                GravarIni(radioIni, "show_controls", "1");
                GravarIni(radioIni, "wheel_volume", "1");
                GravarIni(radioIni, "vol_bar_seconds", "3");
                log("Visual e ajustes da Lafy aplicados.");
            }
            if (o.Overlay)
            {
                string ini = Path.Combine(a.ViseDir, "vise.ini");
                if (!File.Exists(ini)) File.WriteAllText(ini, "[vise]\r\n", new UTF8Encoding(false));
                GravarIni(ini, "enable_overlay", "true");
                log("Overlay do VISE ligado (é ele que desenha os menus na tela).");
            }

            SalvarConfig(a);
            File.WriteAllText(Path.Combine(a.DadosDir, "lafy-instalacao.txt"),
                "Lafy Music " + Versao + " instalado em " + DateTime.Now.ToString("yyyy-MM-dd HH:mm") + "\r\nEmulador: " + (a.Emulador ?? "nao identificado") + "\r\nVISE: " + a.ViseDir + "\r\n",
                new UTF8Encoding(false));
            Completar(a, a.ViseDir);

            if (o.Atalho)
            {
                try { CriarAtalho(); log("Atalho \"Lafy Music\" criado na Área de Trabalho."); }
                catch (Exception ex) { log("Não consegui criar o atalho: " + ex.Message); }
            }
        }

        // Copia o proprio .exe para uma pasta fixa e aponta o atalho para ela.
        public static void CriarAtalho()
        {
            string dir = PastaApp();
            Directory.CreateDirectory(dir);
            string exe = Path.Combine(dir, "Lafy-Music.exe");
            string atual = Assembly.GetExecutingAssembly().Location;
            if (!string.Equals(Path.GetFullPath(atual), Path.GetFullPath(exe), StringComparison.OrdinalIgnoreCase)) File.Copy(atual, exe, true);
            string ico = Path.Combine(dir, "lafy.ico");
            File.WriteAllBytes(ico, RecursoBytes("lafy.ico"));
            string desk = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
            Type t = Type.GetTypeFromProgID("WScript.Shell");
            object sh = Activator.CreateInstance(t);
            object lnk = t.InvokeMember("CreateShortcut", BindingFlags.InvokeMethod, null, sh, new object[] { Path.Combine(desk, "Lafy Music.lnk") });
            Type lt = lnk.GetType();
            lt.InvokeMember("TargetPath", BindingFlags.SetProperty, null, lnk, new object[] { exe });
            lt.InvokeMember("WorkingDirectory", BindingFlags.SetProperty, null, lnk, new object[] { dir });
            lt.InvokeMember("IconLocation", BindingFlags.SetProperty, null, lnk, new object[] { ico });
            lt.InvokeMember("Description", BindingFlags.SetProperty, null, lnk, new object[] { "Lafy Music: escolha o que ouvir e gerencie seus links" });
            lt.InvokeMember("Save", BindingFlags.InvokeMethod, null, lnk, null);
        }

        // Coloca o que falta para o Lafy rodar no ShieldSix, sem trocar arquivo que ja exista.
        static void PrepararShieldSix(Alvo a, Action<string> log)
        {
            using (Stream s = Recurso("payload.zip"))
            using (ZipArchive z = new ZipArchive(s, ZipArchiveMode.Read))
            {
                foreach (ZipArchiveEntry e in z.Entries)
                {
                    string n = e.FullName.Replace('\\', '/');
                    if (e.Name.Length == 0 || !n.StartsWith("emulador/")) continue;
                    Extrair(e, Path.Combine(a.ViseDir, n.Substring("emulador/".Length).Replace('/', Path.DirectorySeparatorChar)), false);
                }
            }
            a.InstalarVise = false;
            log("Preparei o ShieldSix para os mods (VISE e ViceHook).");
            string doShield = Path.Combine(a.ViseDir, "Lafy.asi");
            if (File.Exists(doShield))
            {
                string novo = doShield + ".desativado-pelo-lafy";
                if (File.Exists(novo)) File.Delete(novo);
                File.Move(doShield, novo);
                log("Desativei o Lafy que veio pela aba Mods (os dois juntos tocariam em dobro).");
            }
        }

        public static void Desinstalar(Alvo a, Action<string> log)
        {
            if (!a.TemVise) throw new InvalidOperationException(a.Aviso ?? "VISE não encontrado.");
            if (JogoAberto()) throw new InvalidOperationException("O jogo está aberto. Feche o jogo e tente de novo.");
            string asi = Path.Combine(a.PluginsDir, "vise-luau.asi");
            string bkp = asi + ".original-antes-do-lafy";
            if (File.Exists(bkp)) { File.Copy(bkp, asi, true); File.Delete(bkp); log("Voltei o vise-luau.asi que você tinha antes."); }
            else if (a.LafyInstalado) { File.Delete(asi); log("Plugin do Lafy removido (não havia um original para devolver)."); }
            foreach (string d in Directory.Exists(a.PluginsDir) ? Directory.GetFiles(a.PluginsDir, "*.asi.desativado-pelo-lafy") : new string[0])
            {
                string v = d.Substring(0, d.Length - ".desativado-pelo-lafy".Length);
                if (!File.Exists(v)) { File.Move(d, v); log("Reativei " + Path.GetFileName(v) + "."); }
            }
            string doShield = Path.Combine(a.ViseDir, "Lafy.asi.desativado-pelo-lafy");
            if (File.Exists(doShield) && !File.Exists(Path.Combine(a.ViseDir, "Lafy.asi"))) { File.Move(doShield, Path.Combine(a.ViseDir, "Lafy.asi")); log("Reativei o Lafy da aba Mods."); }
            string logo = Path.Combine(a.ScriptsDir, "lafy");
            if (Directory.Exists(logo)) Directory.Delete(logo, true);
            LimparConfig();
            log("A pasta lafy-custom-radio foi MANTIDA (suas músicas e configurações).");
        }
    }
}
