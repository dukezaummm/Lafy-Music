# Lafy Music

Uma **rádio própria dentro do jogo**: toque o seu Spotify, Apple Music, links do YouTube ou as suas músicas, com capa,
controles e volume na tela. Funciona com o ShieldSix e com outros programas que usam o VISE.

## Requisitos

- Windows 10 ou 11, 64 bits.
- A sua própria cópia do jogo. O Lafy não inclui nem baixa nada do jogo.

## Instalação

1. Baixe o `Lafy-Music.exe` na página de [Releases](https://github.com/dukezaummm/Lafy-Music/releases).
2. (Recomendado) Confira o SHA-256 publicado nas notas da versão.
3. Feche o jogo, abra o programa e siga as telas: pasta, fonte da música e instalar.
4. No ShieldSix, aponte a pasta dele ou use **Detectar sozinho**: o que faltar é instalado junto.
5. No jogo, entre num carro, segure **←** e escolha **Lafy Music**.

O instalador ainda não é assinado. Se o Windows avisar, clique em **Mais informações** e **Executar assim mesmo**.

## Compilar

Visual Studio Build Tools (C++) e CMake para o plugin (`scripts/compilar.bat`). O instalador sai de
`python instalador/empacotar.py`.

Créditos e licenças dos componentes: [THIRD_PARTY.md](THIRD_PARTY.md).
