# Protocolo do Redragon K617RGB-MP

Levantado por engenharia reversa do app oficial para Windows (versão 2.06.04)
e confirmado no aparelho onde indicado. Serve de referência para quem quiser
mexer no `k617ctl` ou portar para outro sistema.

## O que a análise do instalador oficial mostrou

| Item | Resultado |
|---|---|
| Instalador | Inno Setup 5.5.7, 120 arquivos (todos extraídos e conferidos por SHA-1) |
| Programa | App Qt 5 de 32 bits (`Redragon K617RGB-MP magnetic switch keyboard.exe`) |
| Comunicação | HID comum do Windows — **sem driver proprietário** |
| SDK do fabricante | `witmodSdk.dll`, construída sobre a biblioteca open source **hidapi** |
| Formato | *Output reports* de 64 bytes; report ID `0x01` (ou `0x06` na coleção 6) |
| Interfaces USB usadas | 2 ou 3 (`mi_02` / `mi_03`) |
| Teclado testado (USB) | `2e3c:c365` — chip Artery ("YaTeLi 01"), canal de controle na interface 2 |
| Extras do app | Atualização online via FTP, sincronia de tela/música, gravação de macros |

Conclusão: como não existe driver especial e o transporte é HID padrão, dá
para reimplementar o software no Linux. O Linux já expõe as interfaces de
controle do teclado como `/dev/hidrawN`.

## Mapa do protocolo

### Transporte

Pacote de 64 bytes enviado com `write()` no hidraw:

```
byte 0     report ID (0x01; 0x06 se a interface usar a coleção 6)
byte 1     comando
byte 2     sub-comando / leitura(1) ou gravação(0) em vários comandos
byte 3-4   deslocamento/página (em pacotes longos)
byte 5     tamanho dos dados
byte 6..   dados
```

O SDK oficial **remapeia** o código de comando antes de enviar (por
exemplo, o app usa `0x29` e o fio recebe `0x21`). A tabela abaixo já está em
valores do fio.

### Comandos identificados

| Fio | Função (pelos logs do app) | Notas |
|---|---|---|
| `0x01` | Handshake | byte5=1, byte6=1/0 |
| `0x02` | Consulta modo da luz lateral | K617 não tem luz lateral |
| `0x04` | Grava mapeamento de teclas (6 teclas) | 9 bytes de dados |
| `0x05` | Grava mapeamento de teclas (completo) | 21 bytes |
| `0x06` | Teclas multimídia | 4 bytes |
| `0x07` | Luz do teclado (grava; byte2=1 consulta) | ver abaixo |
| `0x08` | Luz lateral | — |
| `0x09` | Dados de luz personalizada | não detalhado |
| `0x0A` | Consulta modo de luz | — |
| `0x0B` | **Entrar em modo firmware** | bloqueado |
| `0x0E` | Verifica se o layout aceita personalização | — |
| `0x13` | Botões de mouse em teclas | 6 bytes |
| `0x14` | Sistema: byte2 0=reset, 1=grava sleep, 2=lê sleep, 3=modo gamepad | — |
| `0x15` | Consulta número de série | — |
| `0x16` | **Grava número de série** | bloqueado |
| `0x17` | Sincronização de luz | — |
| `0x18` | Macros | não detalhado |
| `0x20` | Cor por tecla | pacotes longos |
| `0x21` | Sensibilidade magnética / calibração | ver abaixo |
| `0x22` | Teclas avançadas (DKS/MT) e perfis | 50 bytes |
| `0x24` | SnapTap (byte2 2=lê, 3=grava) | — |
| `0x25` | Tipo de switch (eixo) | — |
| `0x26` | Zona morta superior/inferior | — |

### Respostas confirmadas no aparelho

```
0x15 (série)       01 15 00 00 00 20 | 32 bytes zerados
0x0A (efeitos)     01 0a 00 00 00 12 | 02 01 03 09 04 00 0e 0f 06 07 0b 0c 10 08 a5 5a 04 04
                   (lista de efeitos suportados, marcador a5 5a, 2 bytes a identificar)
0x07 leitura       01 07 00 00 00 0c | efeito brilho-1 velocidade-1 R G B  bgR bgG bgB direção modo-cor apagado
0x21 sub 04        01 21 00 00 00 06 | 04  54 01 01 01 0a
                   curso = byte7 | byte10<<8 = 340 (3,40 mm); demais campos a identificar
```

Leitura por tecla (formato tirado do tratador de respostas do app oficial):

```
pedido   01 21 00 00 00 18 05 <linha> <coluna>
resposta 01 21 00 00 00 .. 05 <modo> P0 R0 Q0 S0 P1 R1 Q1 S1
         acionamento = P0|P1<<8   soltura = R0|R1<<8
         RT desce    = Q0|Q1<<8   RT sobe = S0|S1<<8      (0,01 mm)
```

### Pacote de luz (`0x07`)

```
05: 0x0e (tamanho)
06: efeito (ledType)          07: brilho-1          08: velocidade-1
09-11: cor R G B              12-14: cor de fundo R G B
15: direção                   16: modo de cor (0 se efeito = 0)
17: LEDs apagados (1) / acesos (0)   ← confirmado no aparelho
62-63: carimbo de 16 bits (o app usa o relógio)
O teclado grava e aplica na hora, mas não responde a esse comando.
```

No `k617ctl` os efeitos vão de 1 a 14, na ordem em que o teclado os lista
(resposta do `0x0A`). O byte 6 recebe o código interno correspondente:

| Efeito | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Código | 2 | 1 | 3 | 9 | 4 | 0 | 14 | 15 | 6 | 7 | 11 | 12 | 16 | 8 |

### Pacote de sensibilidade (`0x21`)

```
05: 0x18 (tamanho)
06: modo / sub-comando (0x04 = consulta; 0x03/0x07/0x0F = calibração;
    0x09/0x0A com byte7=1 gravam parâmetros, 0x09 reinicia o teclado)
06: modo (selMode) = 1 se "Secondary sensitivity" + 12 se "Quick trigger"
    0 = normal, 1 = separado, 12 = Rapid Trigger, 13 = Rapid Trigger + separado
07-28: 22 bytes, um por coluna da matriz; bit N = linha N (teclas escolhidas)
29-32: byte baixo de 4 valores   33-36: byte alto dos mesmos 4 valores
       valores = acionamento, soltura, rapid trigger descida, rapid trigger subida (0,01 mm)
       (nomes internos: strengthNum_L, strengthNum_R,
        strengthNum_QuickTrigger_L, strengthNum_QuickTrigger_R)
```

### Matriz de teclas (layout BR)

22 colunas × 6 linhas. A linha 0 (F1–F12) não existe no K617. Lista completa
em `k617ctl keys`.

### Polling, anti-shake e SnapTap

```
polling     01 21 00 00 00 18 09 00            -> resposta byte7 = 1/2/4/8 (1K..8K Hz)
            01 21 00 00 00 18 09 01 <1|2|4|8>  grava e reinicia o teclado
anti-shake  01 21 00 00 00 18 0a 00            -> este firmware responde "09 00": não suportado
SnapTap     01 24 02 00 00 01                  -> byte6 = estado (0 = desligado), byte10/11 = teclas
                                                  (desligado de fábrica; par fa/e5 = não configurado)
            01 24 03 00 00 01 <estado>         grava estado (ainda não exposto)
```

## Proteções no k617ctl

- `0x0B` (entrar no bootloader de firmware) e `0x16` (gravar número de
  série) ficam **bloqueados**. Atualização de firmware errada pode inutilizar
  o teclado.
- Sub-comandos de calibração (`0x03`, `0x07`, `0x0F`) e o `0x09` (reinicia o
  teclado) são recusados no `trigger` e no `raw`.

## O que ainda falta confirmar

1. Valores separados para descer e subir (`--split on`): implementado como no
   app oficial, ainda não testado no aparelho.
2. Ajustes da tela oficial ainda não expostos: zona morta (`0x26`), SnapTap
   (`0x24`), anti-shake (não suportado neste firmware) e calibração.

Um jeito rápido de confirmar o resto: capturar o tráfego USB do app oficial
(Wireshark + USBPcap no Windows) enquanto se mexe em cada controle.
