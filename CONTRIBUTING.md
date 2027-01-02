# Contribuir a ShotSampler

¡Gracias por querer ayudar! ShotSampler es un proyecto **gratuito y de código abierto** (AGPL-3.0).
El repositorio es **público**, los *issues* están abiertos y cualquiera puede proponer cambios
mediante un **Pull Request** desde su propio *fork*. No hace falta ser colaborador ni recibir una
invitación para abrir un issue o enviar un PR.

## Formas de colaborar

- **Reportar un fallo:** abre un [issue](../../issues/new/choose) con el formulario de error.
  Incluye versión de Windows, versión de FL Studio (o del host), versión de ShotSampler, pasos para
  reproducirlo, formato del sample y qué esperabas vs. qué ocurrió. Si puedes, adjunta una captura o
  un proyecto mínimo; **no subas samples con derechos de autor** que no puedas compartir.
- **Proponer una mejora:** abre un issue de tipo *Mejora* antes de escribir código grande, para
  acordar el comportamiento y el diseño.
- **Enviar código o documentación:** haz un *fork*, crea una rama y abre un Pull Request.
- **Probar y compartir:** prueba builds nuevas en FL Studio, reporta resultados y recomienda el
  plugin a otros músicos. También puedes apoyar el proyecto usando
  [AMI: MIDI Instruments](https://play.google.com/store/apps/details?id=com.jairosoler.ami).

## Preparar el entorno (Windows x64)

Requisitos:

- Windows 10/11 x64.
- **Visual Studio 2022 o 2026** con la carga de trabajo *Desarrollo para escritorio con C++*
  (MSVC + CMake) y PowerShell 5.1 o superior.
- No hace falta instalar CMake en el PATH: `build.ps1` usa el de Visual Studio.

Compilar, ejecutar los tests y actualizar `dist\`:

```powershell
.\build.ps1
```

La primera vez, `build.ps1` descarga **JUCE 8.0.15** en `external/JUCE/` (no se versiona en el repo).
El resultado es:

- `dist\ShotSampler.vst3` — plugin VST3 instrumento.
- `dist\ShotSampler Standalone.exe` — app para probar sin DAW.
- `ShotSamplerTests.exe` — tests offline (se ejecutan automáticamente; deben terminar con
  `0 failures`).
- `ShotSamplerQuality.exe` — banco de métricas de Stretch/Resample.

Para validar el VST3 con [pluginval](https://github.com/Tracktion/pluginval) (recomendado antes de
enviar un PR que toque audio o estado):

```powershell
pluginval.exe --strictness-level 5 --validate-in-process "dist\ShotSampler.vst3"
```

## Pautas de código

- **C++20 + JUCE 8**, estilo cercano al de JUCE (espacios antes de paréntesis, 4 espacios de
  indentación, sin tabs). Mantén el código existente coherente y legible.
- **Tiempo real:** el hilo de audio no debe asignar memoria, bloquearse ni hacer E/S. Los cambios de
  parámetros y de orden se publican con atómicos / *seqlock*; respeta ese diseño.
- **Interfaz en español:** los textos visibles para el usuario están en español. `juce::String`
  construido desde `const char*` es solo ASCII: para acentos y símbolos usa `theme::u8("...")` con
  escapes `\uXXXX` (o literales UTF-8 convertidos explícitamente).
- **Estado del plugin:** si cambias el formato guardado, **sube `kStateVersion`** y mantén la carga
  de versiones anteriores (v1–v9). Documenta la migración en `Tests/EngineTests.cpp`.
- **Tests:** añade o actualiza comprobaciones en `Tests/EngineTests.cpp` para cada cambio de
  comportamiento y ejecuta `build.ps1` antes de enviar el PR. Los tests deben quedar en 0 fallos.
- **Documentación:** si el cambio afecta al usuario, actualiza `README.md` y `dist/LEEME.txt` (y la
  captura `docs/screenshot.png` si cambia la interfaz).
- **No subas:** `build/`, `external/JUCE/`, `dist/*.zip`, archivos `.vs/`, ajustes personales de
  `%APPDATA%\ShotSampler\` ni samples privados o con derechos de autor.

## Pull Requests

1. Haz *fork* del repositorio y crea una rama descriptiva desde `main`
   (por ejemplo `fix/anti-click-inicio-rnd` o `feat/nueva-mejora`).
2. Mantén el PR centrado: un tema por PR, cambios pequeños y claros.
3. Describe qué cambia, por qué, cómo lo probaste y si afecta al estado guardado o a la interfaz.
4. Asegúrate de que `.\build.ps1` termina con 0 fallos y, si aplica, que pluginval pasa.
5. Al enviar una contribución aceptas que se publique bajo la **GNU AGPL v3.0**, la misma licencia
   del proyecto. No se requiere firmar un CLA ni cesión de derechos: conservas la autoría de tu
   trabajo.

## Colaboradores con acceso de escritura

Cualquiera puede contribuir mediante *forks* y Pull Requests sin permisos especiales. El acceso de
escritura directo al repositorio (para hacer *push* a ramas o fusionar PRs) solo lo concede el
mantenedor invitando a la persona en **Settings → Collaborators** de GitHub. Si tienes una
contribución continuada y quieres ese acceso, coméntalo en un issue o PR.

## Licencia y avisos de terceros

- El código propio de ShotSampler se publica bajo **AGPL-3.0** (ver [`LICENSE`](LICENSE)).
- Las dependencias de terceros y sus licencias están en
  [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) y en `LICENSES/`.
- Si distribuyes una versión modificada del plugin, debes publicar también su código fuente bajo
  AGPL-3.0 y conservar los avisos de licencia de terceros.
