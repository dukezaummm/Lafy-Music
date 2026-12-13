"""Monta o payload (plugin + dados da radio), o icone e compila o Lafy-Music.exe com o csc.exe que ja vem no Windows.

Uso:  python empacotar.py
Saida: ..\\dist\\Lafy-Music.exe
"""
import os
import subprocess
import sys
import zipfile

AQUI = os.path.dirname(os.path.abspath(__file__))
RAIZ = os.path.dirname(AQUI)
MOD = os.path.join(RAIZ, "mod", "mods")
SAIDA = os.path.join(RAIZ, "dist")
TMP = os.path.join(SAIDA, "_build")
CSC = r"C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe"


def main():
    os.makedirs(TMP, exist_ok=True)
    payload = os.path.join(TMP, "payload.zip")
    plugin = os.path.join(MOD, "plugins", "vise-luau.asi")
    dados = os.path.join(MOD, "plugins", "lafy-custom-radio")
    for f in (plugin, os.path.join(MOD, "scripts", "lafy", "logo.png")):
        if not os.path.exists(f):
            sys.exit("Falta: " + f)
    with zipfile.ZipFile(payload, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.write(plugin, "plugin/vise-luau.asi")
        for f in ("custom-index.lsix", "dj-index.lsix", "logo.png", "radio.ini", "youtube.txt", "plex.txt"):
            z.write(os.path.join(dados, f), "dados/" + f)
        z.write(os.path.join(MOD, "scripts", "lafy", "logo.png"), "scripts-lafy/logo.png")
        # base para emuladores que carregam mods mas nao trazem o VISE (ShieldSix): ViceHook + VISE e licencas
        base = os.path.join(RAIZ, "mod", "emulador")
        for pasta, _, arquivos in os.walk(base):
            for f in arquivos:
                completo = os.path.join(pasta, f)
                z.write(completo, "emulador/" + os.path.relpath(completo, base).replace(os.sep, "/"))

    png = os.path.join(RAIZ, "assets", "lafy.png")
    ico = os.path.join(TMP, "lafy.ico")
    from PIL import Image
    Image.open(png).convert("RGBA").save(ico, sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])

    exe = os.path.join(SAIDA, "Lafy-Music.exe")
    cmd = [CSC, "/nologo", "/target:winexe", "/optimize+", "/codepage:65001", "/out:" + exe, "/win32icon:" + ico,
           "/r:System.dll", "/r:System.Core.dll", "/r:System.Drawing.dll", "/r:System.Windows.Forms.dll",
           "/r:System.IO.Compression.dll", "/r:System.IO.Compression.FileSystem.dll", "/r:System.Web.Extensions.dll",
           "/resource:" + payload + ",payload.zip", "/resource:" + os.path.join(AQUI, "ui.html") + ",ui.html",
           "/resource:" + png + ",lafy.png", "/resource:" + ico + ",lafy.ico",
           os.path.join(AQUI, "Nucleo.cs"), os.path.join(AQUI, "Servidor.cs"), os.path.join(AQUI, "Programa.cs")]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="cp850", errors="replace")
    print(r.stdout.strip())
    print(r.stderr.strip())
    if r.returncode != 0:
        sys.exit("A compilacao falhou.")
    print("OK:", exe, round(os.path.getsize(exe) / 1e6, 1), "MB")


if __name__ == "__main__":
    main()
