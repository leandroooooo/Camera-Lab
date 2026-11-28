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
