# Fontes embutidas

Fontes padrao do Caelestia (`appearanceconfig.hpp`), baixadas em 2026-11-17 apenas dos repositorios oficiais
e copiadas para `<exeDir>/fonts` no build. Nao sao instaladas no Windows.

| Arquivo | Familia | Origem | Versao | Tamanho (bytes) | SHA256 | Licenca |
|---|---|---|---|---|---|---|
| `MaterialSymbolsRounded[FILL,GRAD,opsz,wght].ttf` | Material Symbols Rounded | https://github.com/google/material-design-icons/blob/10ecc14790612ca8fd164e3f4ffe9c16fc50d5b7/variablefont/MaterialSymbolsRounded%5BFILL,GRAD,opsz,wght%5D.ttf | commit 10ecc14790612ca8fd164e3f4ffe9c16fc50d5b7 | 15235612 | 7e74e36533ccee12c2b81e75bfcf3ccf123d3bb7e7e46d65d94445f23db0c97c | Apache-2.0 (`LICENSE-MaterialSymbols.txt`) |
| `CaskaydiaCoveNerdFont-Regular.ttf` | CaskaydiaCove NF | https://github.com/ryanoasis/nerd-fonts/releases/download/v3.5.1/CascadiaCode.zip (entrada `CaskaydiaCoveNerdFont-Regular.ttf`) | nerd-fonts v3.5.1 | 2959676 | fae37ce4fdc965ba5d3caea122b856418dc5dec2e4e638a024c49d681ffce5e9 | OFL-1.1 (`LICENSE-CaskaydiaCove.txt`, a do zip) |
| `Rubik[wght].ttf` | Rubik | https://github.com/google/fonts/blob/7af0d90b4d532ffa4b041937b560c6df4e7b1e95/ofl/rubik/Rubik%5Bwght%5D.ttf | commit 7af0d90b4d532ffa4b041937b560c6df4e7b1e95 | 359804 | 1b3a7437ba2af80e465e773ed60c5036d1ba6ace492d89046dbcf18fb31e4e88 | OFL-1.1 (`LICENSE-Rubik.txt`) |

`CascadiaCode.zip` (56585471 bytes) tem SHA256 1298bf92698afa06185cf1d05e6ae05f2d8a1e8c3cb45ddf4c3035168ab342a1.
Do zip so o Regular entrou: o Caelestia usa a familia mono sem peso (Regular); o `weight(Font.Medium)` do
NotifDock cai no Regular ou no SemiBold mais proximo. Sem itálicos nem outros pesos.
