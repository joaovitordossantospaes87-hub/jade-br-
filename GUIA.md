# Guia da Jade BR

Tudo o que a Jade faz e como usar, no **Anbernic RG35XX H**.

## 1. Os botões
| Botão | O que faz |
|---|---|
| **A** | Abre / confirma |
| **B** | Volta |
| **Y** | No início: vai para os Favoritos. Num jogo da lista: marca como favorito |
| **X** | Num jogo da lista: informações do jogo |
| **MENU** | Configurações (no início) ou o menu do jogo (dentro do jogo) |
| **Select + Start** | Sai do jogo (todos: retrô e Ports) |
| **Segurar MENU + START** | Volta para o início de qualquer lugar |
| **MENU + L1** | Tira print da tela |
| **Volume + / −** | Volume (a barrinha aparece no topo, até dentro dos jogos) |
| **Select + R1 / L1** | Salvar / carregar estado rápido (jogos retrô) |
| **Select + R2 / L2** | Acelerar / desacelerar o jogo (jogos retrô) |

## 2. A tela inicial
- **CONTINUAR**: o último jogo, há quanto tempo você jogou e as horas no total. Aperte **para cima** e **A** para voltar de onde parou.
- **PRATELEIRAS**: Recentes, Favoritos, cada console, **Apps** e **Ports**. Ande com **esquerda/direita** (L1/R1 pulam 3) e abra com **A**.
- Em cima: **Jade BR**, o relógio, o Wi-Fi e a bateria (porcentagem e tempo restante).

## 3. Apps e Ports
- **Apps**: as lojas (**Loja Jade BR** e **Loja OldBits**) e o **Conectar PC**.
- **Ports**: só jogos. O **PortMaster** e o **mono** (para jogos como Stardew Valley e Celeste) já vêm instalados: no primeiro boot a Jade instala os dois sozinha (espere um ou dois minutos antes de abrir um Port).

## 4. Pôr jogos no console
- **Pelo Wi-Fi**: MENU > Conexões > Transferência de arquivos. Abra o endereço que aparecer no navegador do PC ou do celular e arraste os jogos.
- **Pelo cartão**: coloque as ROMs em `Roms/<console>` (ex.: `Roms/GBA`, `Roms/SNES`) e os Ports em `Roms/Ports`.
- A Jade **nunca apaga** seus jogos sozinha.

## 5. Dentro do jogo (botão MENU)
Salvar e carregar estados, conquistas, controles, atalhos, tela, multiplayer (netplay) e sair. Para mudar os atalhos: **MENU > Atalhos**.

## 6. Conquistas
**MENU > Conquistas**: entre com a conta do **RetroAchievements**. Dá para ligar ou desligar por jogo.

## 7. Wi-Fi
**MENU > Conexões > Wi-Fi**. Cada rede fica **salva**: a Jade reconecta sozinha, sem digitar a senha de novo.

## 8. Atualizar a Jade
A partir da **1.2.2**: com Wi-Fi, **MENU > Atualização do sistema**.
- Baixa só o que mudou e pede para reiniciar.
- Se a versão nova não ligar direito, a Jade **volta sozinha** para a anterior.
- Só aceita atualizações assinadas com a chave da Jade BR.

## 9. Instalar do zero
1. Baixe o `JadeBR-v<versão>-rg35xxh.img.xz` em [Releases](../../releases/latest).
2. Grave no cartão com o **Rufus**.
3. ⚠️ Isso apaga a parte de jogos do cartão: faça **backup dos saves** antes (`Saves` no cartão).

## 10. Como a Jade é feita (por dentro)
- É baseada no **ZyperOS** (GPL-3.0): o sistema (Linux) fica numa parte do cartão que não muda, em duas cópias (**A e B**): a atualização grava na cópia que não está em uso, e se der erro o console liga a outra.
- O **início, menus e telas** são o programa da Jade (em C, com SDL), na pasta `ZyperOS` do cartão.
- Os jogos retrô rodam no emulador próprio, com os núcleos do RetroArch; os Ports rodam pelo PortMaster.
- Cada versão nova é publicada aqui no GitHub (**Releases**) por um robô (`.github/workflows/publicar.yml`), e o console lê a versão mais nova de lá.
