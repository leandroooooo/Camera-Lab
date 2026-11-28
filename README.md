# Camera Lab

Plugin de **fonte de câmera** para Resolume Arena 7.22, com foco em performances visuais ao vivo.

> **Status:** projeto em fase de estruturação. Ainda não existe uma versão compilada ou instalável.

## Objetivo

Usar uma webcam ou câmera USB como uma fonte selecionável dentro do Resolume, com controles e efeitos visuais próprios.

## Plano de desenvolvimento

1. **Base FFGL:** integrar o SDK oficial e criar uma fonte mínima.
2. **Captura:** enumerar câmeras, selecionar um dispositivo e capturar frames no Windows.
3. **Integração:** enviar os frames para uma textura OpenGL e exibir a fonte no Resolume.
4. **Controles:** espelhamento, brilho, contraste, saturação, matiz, zoom e posição X/Y.
5. **Efeitos:** RGB Split, glitch, caleidoscópio, espelhamentos, negativo, posterização e pixelização.
6. **Estabilidade:** testar troca/desconexão de câmera, encerramento e desempenho.

## Tecnologias previstas

- C++ e SDK FFGL do Resolume.
- Windows Media Foundation para captura de vídeo.
- OpenGL para transferência e renderização dos frames.
- GitHub Actions para automatizar builds Windows x64.

## Documentação

- [Arquitetura técnica](docs/ARQUITETURA.md)
- [Roteiro de desenvolvimento](docs/ROADMAP.md)

## Compatibilidade pretendida

- Resolume Arena 7.22.
- Windows 10/11 de 64 bits.

A compatibilidade será confirmada durante os testes no Resolume. Os recursos listados são objetivos de desenvolvimento, não funcionalidades já disponíveis.

## Primeira implementação FFGL

O código inicial da fonte está em `src/FFGLCameraLab.cpp` e `src/FFGLCameraLab.h`. A compilação automatizada usa o exemplo oficial **Gradients** do SDK como base de projeto e integra a captura da primeira câmera disponível via Windows Media Foundation.

**Limitação desta etapa:** a seleção entre várias câmeras e os controles de imagem ainda serão adicionados depois. A câmera inicial é a primeira câmera de vídeo enumerada pelo Windows. O plugin só deve ser considerado pronto após o build do GitHub Actions e o teste real no Arena 7.22.

O workflow publica a DLL como artefato do GitHub Actions quando a compilação termina com sucesso.
