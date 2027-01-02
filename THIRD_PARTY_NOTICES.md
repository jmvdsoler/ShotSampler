# Avisos de terceros y licencias

ShotSampler es software libre y de código abierto. El código propio del proyecto se publica bajo la
**GNU Affero General Public License v3.0** (ver [`LICENSE`](LICENSE)). Este archivo reúne las
licencias de las bibliotecas de terceros incluidas en el código o en los binarios distribuidos.

## Resumen

| Componente | Versión | Uso en ShotSampler | Licencia | Texto |
|---|---|---|---|---|
| **ShotSampler** | 1.2.2 | Código propio (motor, UI, tests, herramientas) | AGPL-3.0 | [`LICENSE`](LICENSE) |
| **JUCE** | 8.0.15 | Framework de audio/plugin/GUI (compilado dentro del VST3 y del Standalone) | Dual AGPL-3.0 / comercial; este proyecto lo usa bajo **AGPL-3.0** | [`LICENSES/JUCE-LICENSE.md`](LICENSES/JUCE-LICENSE.md) |
| **libwavpack** | 5.9.0 | Decodificación de samples WavPack (`.wv`) | BSD-3-Clause | [`LICENSES/libwavpack-COPYING.txt`](LICENSES/libwavpack-COPYING.txt) |

## JUCE 8.0.15 y sus dependencias

JUCE es © Raw Material Software Limited y se distribuye con doble licencia: AGPL-3.0 o una licencia
comercial. ShotSampler se publica bajo AGPL-3.0 y usa JUCE bajo esa misma licencia. El código fuente
exacto de JUCE 8.0.15 está disponible en:

- https://github.com/juce-framework/JUCE/tree/8.0.15
- https://github.com/juce-framework/JUCE/archive/refs/tags/8.0.15.zip

`build.ps1` descarga automáticamente esa versión exacta en `external/JUCE/` (no se versiona en este
repositorio). El texto de la licencia de JUCE y la lista de sus dependencias están en
[`LICENSES/JUCE-LICENSE.md`](LICENSES/JUCE-LICENSE.md).

Los módulos de JUCE que compila este proyecto incluyen, a su vez, código de terceros con sus propias
licencias permisivas. Sus textos están copiados en `LICENSES/JUCE/`:

| Dependencia de JUCE | Licencia | Texto |
|---|---|---|
| FLAC (libFLAC) | BSD-3-Clause | [`LICENSES/JUCE/FLAC-Licence.txt`](LICENSES/JUCE/FLAC-Licence.txt) |
| Ogg Vorbis / libvorbis | BSD-3-Clause | [`LICENSES/JUCE/Ogg-Vorbis-Licence.txt`](LICENSES/JUCE/Ogg-Vorbis-Licence.txt) y [`LICENSES/JUCE/libvorbis-COPYING.txt`](LICENSES/JUCE/libvorbis-COPYING.txt) |
| VST3 SDK | MIT | [`LICENSES/JUCE/VST3-SDK-LICENSE.txt`](LICENSES/JUCE/VST3-SDK-LICENSE.txt) |
| zlib | zlib | [`LICENSES/JUCE/zlib-LICENSE.txt`](LICENSES/JUCE/zlib-LICENSE.txt) |
| libpng | PNG Reference Library License 2 (zlib/MIT-style) | [`LICENSES/JUCE/pnglib-LICENSE.txt`](LICENSES/JUCE/pnglib-LICENSE.txt) |
| libjpeg (jpglib) | Independent JPEG Group License | [`LICENSES/JUCE/jpglib-README.txt`](LICENSES/JUCE/jpglib-README.txt) |
| HarfBuzz | Old MIT | [`LICENSES/JUCE/harfbuzz-COPYING.txt`](LICENSES/JUCE/harfbuzz-COPYING.txt) |
| SheenBidi | Apache-2.0 | [`LICENSES/JUCE/sheenbidi-LICENSE.txt`](LICENSES/JUCE/sheenbidi-LICENSE.txt) |

La decodificación MP3 (`JUCE_USE_MP3AUDIOFORMAT=1`) usa el códec MP3 incluido por JUCE en
`juce_MP3AudioFormat.cpp`, cubierto por la licencia de JUCE; consulta las advertencias del propio
archivo y la nota de patentes de JUCE si distribuyes el plugin en tu propia build.

## libwavpack 5.9.0

La decodificación de archivos WavPack (`.wv`) usa **libwavpack 5.9.0** de David Bryant, incluida en
`external/wavpack/` bajo licencia **BSD-3-Clause**. El texto completo está en
[`LICENSES/libwavpack-COPYING.txt`](LICENSES/libwavpack-COPYING.txt) y en
[`external/wavpack/COPYING`](external/wavpack/COPYING).

## Marcas y afiliación

- **FL Studio** es una marca de Image-Line. ShotSampler es un proyecto independiente y no está
  afiliado, patrocinado ni respaldado por Image-Line.
- **AMI: MIDI Instruments** y **Google Play** son marcas de sus respectivos titulares.
- **VST3** es una tecnología de Steinberg Media Technologies GmbH.

## Garantía

El software se distribuye «tal cual», sin garantía de ningún tipo, tal como se detalla en la
AGPL-3.0 y en las licencias de terceros anteriores. Consulta [`LICENSE`](LICENSE).
