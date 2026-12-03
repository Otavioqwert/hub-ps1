# Hub PS1

Biblioteca desktop de imagens locais de PlayStation 1. A interface C++/Qt chama um worker Python por subprocesso. O worker indexa caminhos, formatos e tamanhos em SQLite. A importação preserva os arquivos nas pastas de origem. Importe o `.cue` de um disco com múltiplas faixas para registrar o conjunto em uma linha.

## Início rápido no Windows

Baixe ou clone a branch `frontend/cover-flow` completa e extraia o ZIP. Execute `setup.bat` uma vez. Ele instala ou prepara Python, ferramentas C++ do Visual Studio 2022, CMake, Qt e o DuckStation oficial, e compila a Hub. A instalação usa internet e pode exigir confirmação do Windows. Em seguida, abra `start.bat`.

O DuckStation precisa de uma BIOS obtida do seu próprio console, configurada no primeiro uso do emulador. Na Hub, importe sua imagem em **Ajustes → Importar jogos…**. É possível substituir o emulador em **Ajustes → Selecionar emulador…**.

O setup aceita Windows x64. Use `start.bat --demo` para abrir a demonstração visual.

## Compilação manual

Requer Qt 6.5 ou posterior com Widgets, compilador C++17, CMake 3.21 ou posterior e Python 3.10 ou posterior.

No Developer PowerShell do Visual Studio, ajuste o caminho ao kit Qt instalado.

```powershell
cmake -S . -B build -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64
cmake --build build --config Release
$env:Path = 'C:\Qt\6.8.3\msvc2022_64\bin;' + $env:Path
.\build\Release\hub-ps1.exe
```

No Linux, use `cmake -S . -B build`, `cmake --build build` e `./build/hub-ps1`. Se o Qt foi instalado em uma pasta personalizada, informe o caminho em `-DCMAKE_PREFIX_PATH`. Em ambos os sistemas, `HUB_PYTHON` pode apontar para um executável Python específico.

## Testar

```sh
python -m unittest discover -s tests -v
```

Use **Ajustes → Importar jogos…** para catalogar imagens locais. Se houver um JPG ou PNG com o mesmo nome e na mesma pasta da imagem, a Biblioteca usa esse arquivo como capa. Por exemplo, `Jogo.cue` pode usar `Jogo.jpg`.

As setas esquerda e direita, rodas de mouse, arraste horizontal e clique nas capas laterais mudam a seleção. Enter, Espaço ou o botão A de um controle iniciam o jogo selecionado. O controle usa XInput no Windows e SDL2, quando disponível, no Linux.

Em **Ajustes → Selecionar emulador…**, aponte para um executável que aceite o caminho da imagem como argumento. Também é possível configurar `HUB_PLAYER`. A aba **Sessão Cache** mostra se o emulador está em execução. Jogos locais recebem o badge **Pronto** e o worker verifica a imagem e suas faixas ao jogar. A compactação e a extração sob demanda entram na etapa do motor C++.

Use `--demo` ao abrir o aplicativo para ver quatro capas fictícias, ou selecione **Abrir demonstração** em Ajustes. Para importar imagens na inicialização, passe seus caminhos como argumentos.

## Busca no Internet Archive

Na Biblioteca, use **Buscar online**, selecione um resultado e clique em **Ver arquivos**. Selecione um CHD, ISO ou PBP e clique em **Instalar**. A Hub mostra o progresso, confere o tamanho e o SHA-1 quando disponível e adiciona o arquivo ao catálogo. Clique em **Jogar** para abri-lo no emulador configurado. A busca usa os metadados públicos e pode incluir itens de outros sistemas. A instalação direta cobre arquivos individuais CHD, ISO e PBP. Para BIN/CUE e múltiplas faixas, baixe o conjunto e use **Adicionar** para importar o CUE.
