# K617 Linux

Configura o teclado **Redragon K617RGB-MP (Fizz Magnetic+)** direto no Linux,
sem Wine nem máquina virtual. Ajusta a iluminação, o ponto de acionamento dos
switches magnéticos, o Rapid Trigger e a taxa de polling — por um app com
interface gráfica (**K617 Teclado**) ou pelo terminal (`k617ctl`).

![Interface do K617 Teclado](docs/interface.png)

> Ferramenta independente, **não oficial** da Redragon. Testada no K617RGB-MP
> ABNT2 (USB `2e3c:c365`) no Ubuntu com GNOME. Só para PCs de 64 bits (amd64).

## Onde baixar

A versão mais recente fica na página de
[**Releases**](https://github.com/artemisfoll/k617-linux/releases/latest).
Em **Assets**, baixe o arquivo `k617-teclado_amd64.deb`.

Ou pelo terminal:

```bash
cd ~/Downloads
wget https://github.com/artemisfoll/k617-linux/releases/latest/download/k617-teclado_amd64.deb
```

Na mesma página também tem o `k617ctl` avulso (um executável só, sem
instalar nada) e o pacote com a versão no nome, para quem quiser guardar.

## Instalar

```bash
cd ~/Downloads
sudo apt install ./k617-teclado_amd64.deb
```

Depois, **desconecte e reconecte o cabo do teclado** e abra **K617 Teclado**
no menu de aplicativos.

O pacote instala:

- o app **K617 Teclado** no menu, com ícone;
- o comando `k617ctl` em `/usr/bin`, para usar no terminal;
- a permissão para o seu usuário falar com o teclado, sem `sudo`.

O aviso do apt sobre o usuário `_apt` não conseguir ler o arquivo é normal
quando o `.deb` está na pasta Downloads, e não atrapalha a instalação.

## Como usar o app

Abra **K617 Teclado** pelo menu, ou rode `k617ctl gui` no terminal. O app abre
numa janela própria se você tiver Chrome, Chromium, Edge, Brave ou Vivaldi;
senão, abre numa aba do navegador padrão. Fechar a janela encerra o programa.

**Teclado.** O desenho do seu K617 mostra as teclas na cor dos LEDs, com uma
prévia animada do efeito escolhido. Cada tecla mostra a profundidade do
acionamento (a barrinha) e se o Rapid Trigger está ativo (ponto cheio) ou
inativo (anel).

**Acionamento** (à direita do teclado). Vale sempre para todas as teclas e
**grava sozinho** quando você solta o slider ou muda uma chave — não tem botão
de aplicar.

- *Acionamento*: a que profundidade a tecla conta como apertada (0,10 a 3,40 mm).
- *Rapid Trigger*: a tecla solta assim que você começa a subir e aperta de novo
  assim que começa a descer, sem esperar voltar ao ponto de acionamento.
  *Sensibilidade* é quanto o dedo precisa se mover para isso acontecer.
- *Valores separados para descer e subir*: permite um ponto de soltura e uma
  sensibilidade de subida diferentes dos de descida.

**Luz.**

- A chave ao lado do título acende ou apaga os LEDs.
- Os efeitos aparecem pelo nome: Respiração, Neon, Onda, Aurora, Cintilar,
  Estático, Fogos, Digitação, Radar, Ondulação, Reativo, Cruz, Ritmo musical
  e Listras.
- Brilho e velocidade vão de 1 a 5.
- A cor sai do painel de cores, do código `#rrggbb` (Enter aplica) ou das
  cores prontas.
- Escolher um efeito ou uma cor com os LEDs apagados acende de novo.

**Taxa de polling.** De 1K a 8K Hz. Ao aplicar, o teclado reinicia por alguns
segundos, por isso o app pede confirmação.

## Como usar no terminal

Tudo o que o app faz também funciona pelo `k617ctl`. Os comandos de leitura
nunca mudam nada:

```bash
k617ctl list              # acha o teclado entre os dispositivos
k617ctl light-get         # luz atual: efeito, brilho, velocidade, cor
k617ctl trigger-get --all # acionamento e Rapid Trigger das 63 teclas
k617ctl settings-get      # taxa de polling
k617ctl --help            # todos os comandos
```

Luz (aplica na hora e muda só o que você informar):

```bash
k617ctl light --color 00ff00         # troca só a cor
k617ctl light --mode 3 --speed 5     # efeito 3 (de 1 a 14) e velocidade
k617ctl light --brightness 2         # brilho de 1 a 5
k617ctl light-off                    # apaga os LEDs
k617ctl light-on                     # acende de novo
k617ctl light-scan                   # mostra os 14 efeitos e volta ao atual
```

Acionamento (valores em mm). Sem `--send`, só mostra o antes e depois; com
`--send`, grava e confere:

```bash
k617ctl trigger --all --press 1.2 --send                   # ponto de acionamento
k617ctl trigger --all --rt on --rt-press 0.3 --send        # liga o Rapid Trigger
k617ctl trigger --keys W,A,S,D --press 1.0 --send          # só algumas teclas
k617ctl trigger --all --rt off --split off --press 1.7 --rt-press 0.01 --send  # padrão de fábrica
```

Os nomes de tecla aceitos em `--keys` aparecem em `k617ctl keys`.

Polling (o teclado reinicia ao aplicar):

```bash
k617ctl polling --hz 8000 --send
```

## Atualizar

Baixe o `.deb` novo e instale do mesmo jeito (`sudo apt install ./…`).

O pacote também apaga atalhos e cópias antigas do programa que passariam na
frente da versão nova. Se uma janela de versão anterior estiver aberta, ela é
fechada e a nova abre no lugar.

## Remover

```bash
sudo apt remove k617-teclado
```

## Problemas comuns

**O app abre, mas diz que não encontrou o teclado.** Desconecte e reconecte o
cabo depois de instalar, para a permissão valer. `k617ctl list` mostra o
teclado e se o acesso está liberado (`ok`) ou `negado`.

**O atalho do menu não abre depois de atualizar.** O GNOME pode ter guardado
um atalho antigo na memória da sessão. Saia e entre de novo na sessão (ou
reinicie). Para resolver na hora, sem sair:

```bash
mkdir -p ~/.local/bin && ln -sf /usr/bin/k617ctl ~/.local/bin/k617ctl
```

**Qualquer outra coisa.** O script [`diagnostico.sh`](diagnostico.sh) junta
versão instalada, atalhos, permissões e o log da sessão em `diagnostico.txt`,
na mesma pasta. Ele só lê informações e, no fim, abre a interface pelo
terminal:

```bash
bash diagnostico.sh
```

## Compilar do código-fonte

Precisa de `gcc` (com `libc6-dev`), `python3` e `dpkg-deb`:

```bash
git clone https://github.com/artemisfoll/k617-linux
cd k617-linux
./build_deb.sh            # gera dist/k617-teclado_<versão>_amd64.deb e dist/k617ctl
```

O executável é compilado estaticamente: um arquivo só, sem dependências.

| Arquivo | O que é |
|---|---|
| `k617ctl.c` | comandos de terminal e comunicação com o teclado (`/dev/hidraw`) |
| `gui.c` | servidor local da interface (só aceita conexões da própria máquina) |
| `gui.html` | a interface; vai embutida no executável |
| `deb/` | regra de permissão (udev), atalho do menu e scripts do pacote |
| `docs/protocolo.md` | o protocolo USB do teclado, levantado por engenharia reversa |

### Publicar uma versão

Mude `VERSION` em `k617ctl.c`, faça o commit e envie para a `main`. O GitHub
Actions compila, cria a tag (`v0.9.3`, por exemplo) e publica a versão em
Releases com o `.deb` e o executável. Push sem mudança de versão só compila,
para conferir que o build continua passando.

## Segurança

O app só aceita conexões da própria máquina, com um código novo a cada
abertura. Comandos que podem inutilizar o teclado ficam bloqueados: modo de
atualização de firmware, gravação do número de série e calibração dos
sensores.

## Licença

[MIT](LICENSE). Redragon e K617 são marcas dos seus donos; este projeto não
tem ligação com a Redragon.
