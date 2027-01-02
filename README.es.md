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
| ✅ | **Micrófono** | Una app puede grabar y reproducir lo grabado (probado con Notas de Voz). Llamadas, todavía no. Necesita el plug-in de audio en el teléfono ([docs/AUDIO.md](docs/AUDIO.md)) |
| ✅ | **Brillo de la pantalla** | Con el control de siempre de iOS |
| ✅ | **Nivel de batería** | iOS recibe la carga real de la batería |
| ✅ | **Flash / linterna** | Probado y confirmado desde el kernel (todavía sin el botón del Centro de Control) |
| ✅ | **Vibración** | Los toques hápticos de iOS se sienten como en un iPhone X (probado con una app de prueba) y el teclado vibra; al desbloquear no vibra, igual que el iPhone X. Llamadas y avisos sin probar. Necesita el plug-in de audio en el teléfono ([docs/HAPTICS.md](docs/HAPTICS.md)) |
| ✅ | **Conexión USB** | Para manejar el teléfono desde una computadora |

## Qué falta

| | | |
| :-: | --- | --- |
| 🚧 | **Internet (Wi-Fi)** | En desarrollo |
| 🚧 | **Gráficos fluidos** | En desarrollo |
| 🚧 | **Cámaras frontal y trasera** | En desarrollo |
| 🚧 | **Bluetooth** | Experimental: un parlante se conecta y suena, el sonido sale entrecortado. [Cómo activarlo](docs/BLUETOOTH.md) |
| ❌ | **Tarjeta SIM** | Sin llamadas, mensajes ni datos móviles |
| ❌ | **Auriculares** | Sin hacer |
| ❌ | **Lo que necesita iniciar sesión con Apple** | iMessage, FaceTime y App Store **no funcionan**, ni otras cosas que necesiten autenticarse con Apple |
| ❌ | **Giroscopio** | Todavía no funciona |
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
