# Black's Sttuverb
Reverse reverb y stutters para voces. VST3 (Windows y macOS) y AU (macOS).

## Subir y compilar
    git init -b main && git add . && git commit -m "Black's Sttuverb 1.0"
    gh auth login
    gh repo create blacks-sttuverb --private --source=. --push
Los binarios salen en GitHub > Actions > Build > Artifacts.

## Instalar
- Windows: copiar `Blacks Sttuverb.vst3` a `C:\Program Files\Common Files\VST3`
- macOS: `.vst3` a `~/Library/Audio/Plug-Ins/VST3`, `.component` a `~/Library/Audio/Plug-Ins/Components`
  y correr `xattr -cr` sobre cada uno.

## Uso
Insertar en el canal de voz, Record, reproducir la frase, ajustar, Preview y Drag to DAW.
Poner el audio arrastrado justo antes de la frase (termina donde ella empieza).
