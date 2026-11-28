# Arquitetura técnica — Camera Lab

## Tipo de plugin

O projeto será uma fonte FFGL (`FF_SOURCE`). Uma fonte não recebe uma textura de entrada do Resolume: ela produz a própria imagem de vídeo.

## Fluxo de vídeo pretendido

```text
Webcam / câmera USB
        |
        v
Windows Media Foundation
        |
        v
Frame capturado
        |
        v
Upload para textura OpenGL
        |
        v
Processamento visual
        |
        v
Saída FFGL_SOURCE para o Resolume
```

## Módulos

- **Captura:** localizar dispositivos, iniciar/parar a sessão e receber frames.
- **Integração FFGL:** implementar o ciclo de vida e a saída de textura exigidos pelo SDK.
- **Renderização:** transferir os frames para OpenGL e apresentar a imagem.
- **Efeitos:** aplicar ajustes e efeitos em etapas posteriores.

## Requisitos de robustez

- A captura não deve bloquear a thread de renderização do Resolume.
- O encerramento deve liberar câmera, callbacks, texturas e demais recursos.
- Troca e desconexão do dispositivo precisam ser tratadas com segurança.
- Resolução e taxa de quadros devem respeitar os formatos oferecidos pela câmera.
- O comportamento será validado no Windows e no Resolume Arena 7.22.

## Nota

Esta é a arquitetura planejada. Não significa que a captura ou o plugin já estejam implementados.
