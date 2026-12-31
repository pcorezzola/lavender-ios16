<div align="center">

# iOS 16 en un Redmi Note 7

**Un iOS 16 de verdad, funcionando en un Xiaomi que fue hecho para Android.**

![iOS](https://img.shields.io/badge/iOS-16.7.16-0A84FF?style=flat-square&logo=apple&logoColor=white)
![Equipo](https://img.shields.io/badge/Redmi_Note_7-lavender-FF6900?style=flat-square&logo=xiaomi&logoColor=white)
![Estado](https://img.shields.io/badge/estado-experimental-FFB300?style=flat-square)

[English](README.md) · Español

<img src="docs/images/home-screen.jpg" width="240" alt="Pantalla de inicio de iOS 16 en el Redmi Note 7">
&nbsp;
<img src="docs/images/settings.jpg" width="240" alt="La app Configuración">
&nbsp;
<img src="docs/images/siri-setup.jpg" width="240" alt="Pantalla de configuración de Siri">

</div>

## ¿De qué va esto?

iOS solo funciona en los teléfonos de Apple. Este proyecto logra que arranque en un **Redmi Note 7**, un teléfono Android
de 2019.

No es un tema ni un launcher que imita a un iPhone. Es el sistema de Apple corriendo directamente en el teléfono. Para eso
adaptamos el *kernel* (el corazón del sistema, que Apple publica como código abierto) y escribimos las partes que le
permiten a iOS usar la pantalla, el táctil, el altavoz y el resto del hardware del Xiaomi.

Es un proyecto de investigación hecho por gusto. **No está listo para usarse como teléfono de todos los días.**

## Qué ya funciona

| | | |
| :-: | --- | --- |
| ✅ | **Arranca** | Llega a la pantalla de bloqueo y a la de inicio, y abre Configuración |
| ✅ | **Táctil** | Toques y deslizamientos |
| ✅ | **Botones laterales** | Encendido y volumen |
| ✅ | **Chip gráfico (GPU)** | iOS ya puede dibujar con él, aunque todavía lento |
| ✅ | **Sonido** | Los tonos de llamada y los avisos suenan por el altavoz |
| ✅ | **Brillo de la pantalla** | Con el control de siempre de iOS |
| ✅ | **Nivel de batería** | iOS recibe la carga real de la batería |
| ✅ | **Flash / linterna** | Funciona desde el kernel y desde la app a medida `LavenderCam.app` (botón `LUZ` vía `LVCAM_IOC_TORCH`; todavía sin el botón del Centro de Control) |
| ✅ | **Cámaras (app a medida)** | Las 3 cámaras (trasera principal `S5KGM1`, frontal `OV13855` y auxiliar 5MP `S5K5E8`) funcionan en vivo (~1 FPS de preview) en `LavenderCam.app` junto con GPU, audio y táctil |
| ✅ | **Conexión USB** | Para manejar el teléfono desde una computadora |

## Qué falta

| | | |
| :-: | --- | --- |
| 🚧 | **Internet (Wi-Fi)** | En desarrollo |
| 🚧 | **Gráficos fluidos** | En desarrollo |
| 🚧 | **App nativa de Cámara** | En desarrollo (`AppleH10CamIn` / `applecamerad` / `mediaserverd`; las cámaras + flash ya funcionan en la app a medida `LavenderCam.app`) |
| ❌ | **Bluetooth** | Sin empezar |
| ❌ | **Tarjeta SIM** | Sin llamadas, mensajes ni datos móviles |
| ❌ | **Micrófono y auriculares** | Por ahora solo el altavoz |
| ⚠️ | **Fallas del sistema** | Algunos widgets quedan vacíos y algunas apps o servicios se cierran solos |

## En qué estamos ahora

Estamos trabajando en dos cosas principales:

**1. El Wi-Fi**, para que el teléfono tenga internet.

**2. Llegar a 30 cuadros por segundo.** Cuantos más cuadros por segundo (FPS), más fluidas se ven las animaciones:

| Cómo se dibuja la pantalla | Hoy | Objetivo |
| --- | :-: | :-: |
| Con el procesador (CPU) | unos 20 FPS | – |
| Con el chip gráfico (GPU) | unos 10 FPS | **30 FPS** |

Sí, hoy la GPU es más lenta que el procesador. Recién empezó a funcionar con iOS y le falta mucho ajuste; cuando esté
lista, debería ser la más rápida de las dos y dejar el procesador libre para las apps.

## ¿Puedo probarlo?

Solo si tenés un Redmi Note 7 con el bootloader desbloqueado, sabés flashear teléfonos y aceptás que **se borra todo lo
que tenga guardado**. No hay una descarga lista para usar: los archivos de Apple no están incluidos y cada persona tiene
que conseguirlos por su cuenta.

- [Guía rápida](docs/QUICKSTART.md): cómo armar la versión actual
- [Instalarlo y arrancarlo](docs/BOOT.md)
- [Volver a Android](docs/RESTORE.md)

Las guías están en inglés. No lo uses con tu Apple ID ni con tus datos personales.

## ¿Querés saber más?

| | |
| --- | --- |
| [Resumen técnico](docs/TECHNICAL.md) | Cómo funciona todo por dentro, con mediciones |
| [Logros](docs/ACHIEVEMENTS.md) | Qué se consiguió y cuándo |
| [Próximos pasos](docs/ROADMAP.md) | Lo que viene |
| [Problemas y soluciones](docs/TROUBLESHOOTING.md) | Cuando algo falla |
| [lavender-metal](https://github.com/pcorezzola/lavender-metal) | La parte de la GPU, en su propio repositorio |

¿Tenés un Redmi Note 7 y querés ayudar? Abrí un *issue* y contanos qué probaste.

## Gracias

Este proyecto se apoya en el trabajo de otros: [ios-lavender](https://github.com/aLpHa-Git-69/ios-lavender),
[ios-sweet](https://github.com/dipa-studio/ios-sweet), [bergamota](https://github.com/ry-diffusion/bergamota),
[ios-topaz](https://github.com/MakrSas/ios-topaz) y [HackiOS](https://github.com/oosexgang/hakios-xnu-kernel).
El detalle está en [NOTICE.md](NOTICE.md).

## Legal

Proyecto de investigación sin fines comerciales, sin relación con Apple ni Xiaomi. Este repositorio no contiene archivos
de iOS de Apple. Ver [docs/LEGAL.md](docs/LEGAL.md).
