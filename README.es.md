# IntelBTUnified

**Un solo kext para el Bluetooth Intel en Hackintosh.** Sustituye a `IntelBluetoothFirmware` + `IntelBTPatcher` + `BlueToolFixup`
(plugin de Lilu + driver de carga de firmware en el mismo bundle). Solo macOS 12 (Monterey) o posterior, Intel/x86_64, OpenCore.

[English](README.md) · **Español**

## Estado

| | |
|---|---|
| Probado | **Intel AX210** (USB `8087:0032`), macOS 26.7 (Tahoe), Core i7‑6700T, OpenCore, Lilu 1.7.3. Carga el firmware, conecta y reproduce audio A2DP (auriculares clásicos). |
| Sin probar | El resto de chips de `devices.txt`, macOS 12 – 25, y dispositivos BLE (el parche de dirección aleatoria solo se nota con BLE). La protección de revalidación (ver abajo) aún no se ha visto actuar: solo se dispara tras muchas horas encendido. El emparejamiento de dispositivos BLE HID nuevos (ratones, teclados) no está cubierto (ver la nota en ForbiddenItlwm). `-btlfxa2dpcheck` (AirPods) está sin probar: se buscan probadores. |
| Problema conocido | Al despertar de la suspensión, el Bluetooth puede dejar de funcionar hasta que se apaga y se vuelve a encender; una app que lo apaga durante la suspensión, como Bluesnooze, lo evita (ver [Bluetooth tras la suspensión](#bluetooth-tras-la-suspensión)). Causa sin establecer. |
| Sin confirmar | Los mensajes de kernel de los parches (`ibtp`, `btlfx`): el buffer de `dmesg` los había perdido cuando se miró. |

Úsalo bajo tu responsabilidad: es código de kernel sin firmar. Conserva los kexts originales para poder volver atrás.

## Chips soportados

La lista sale de [`devices.txt`](devices.txt) y es la única fuente de verdad (genera la tabla del driver y las personalidades del `Info.plist`).
IDs de producto con vendor `0x8087`: `0025` `0026` `0029` `0032` `0033` `0035` `0036` `0038` `07dc` `0a2a` `0a2b` `0aa7` `0aaa`.
Un ID que no esté en la tabla se rechaza en vez de tratarse como Gen2 en silencio. Para añadir un chip: una línea en `devices.txt`
(y su firmware en `fw/` si hace falta) y recompilar. En la práctica, solo se ha ejercitado el camino de Gen3 (AX210).

## Firmware

`fw/` contiene los ficheros que el driver sube al chip. Desde la 1.3.0 (estrenado en la 1.3.0b1), el `ibt-0041-0041.sfi` del AX210 viene de
[linux-firmware](https://gitlab.com/kernel-firmware/linux-firmware) (`BT_Solar_REL82251_23.50.26393.82251`, compilado el 2026-09-23,
commit `52745e5d9b2b`). Hasta la 1.2.0 era la versión de octubre de 2023 que traía IntelBluetoothFirmware. Desde la 1.3.4b1, los `ibt-20-*`
del AX200 también vienen de linux-firmware (`BT_CyclonePeak_A0_REL53636`, compilado el 2024-08-13; antes era una versión de diciembre
de 2019, ver [#6](https://github.com/laguillo/IntelBTUnified/issues/6)); no se han probado aquí. El resto de ficheros son
los que trae IntelBluetoothFirmware (actualizados allí por última vez en febrero de 2024).

El chip conserva su firmware al reiniciar, así que un firmware nuevo solo se carga tras apagar del todo. Para ver cuál está
funcionando:

```sh
system_profiler SPBluetoothDataType | grep "Firmware Version"
```

En un AX210 muestra `v12619` con el firmware de la 1.3.0 y `v13719` con el anterior (el número no es una fecha).

## Instalación (OpenCore)

1. Descarga el zip de [Releases](../../releases) (o compílalo, ver abajo): `…-AX210-AX211.zip` lleva solo el firmware del AX210/AX211
   (≈1,6 MB); `…-full.zip` lleva todos los firmwares (≈11 MB). **AX211 con la 1.3.1 o anterior: usa el zip full.** El zip AX210 de
   esas versiones solo trae el `ibt-0041-0041` del AX210, no los `ibt-0040-0041` / `ibt-1040-0041` que pide un AX211.
2. Copia `IntelBTUnified.kext` a `EFI/OC/Kexts/`.
3. En `config.plist` → `Kernel → Add`: **quita `IntelBluetoothFirmware`, `IntelBTPatcher` y `BlueToolFixup`** y añade este **después de Lilu**.
   Cargarlos a la vez aplicaría los parches dos veces.
4. En `NVRAM → Add → 7C436110-AB2A-4BBB-A880-FE41995C9F82` añade `bluetoothExternalDongleFailed` (Data, `00`) y
   `bluetoothInternalControllerInfo` (Data, `0000000000000000000000000000`), y pon los dos nombres en `NVRAM → Delete` con el mismo
   GUID (OpenCore solo sobrescribe las variables que están ahí). El
   [README](https://github.com/acidanthera/BrcmPatchRAM#bluetoolfixupkext) de BlueToolFixup las pide para el Bluetooth de Intel; si
   usabas BlueToolFixup, seguramente ya las tienes. Este kext no las pone. En macOS 14 y anteriores, `-btlfxnvramcheck` puede
   sustituirlas (el README de BlueToolFixup dice que es mucho menos eficiente); desde macOS 15 el kext ignora ese boot-arg. La
   máquina de pruebas tiene las dos; sin ellas no se ha probado.
5. Reinicia y comprueba:
   - `ioreg -rc IntelBluetoothFirmware | grep fw_name` → `ibt-0041-0041.sfi` en un AX210 (`(already running)` si el chip conservó el
     firmware tras un reinicio sin cortar la alimentación; es normal, pero entonces un firmware nuevo solo se carga tras apagar
     del todo, ver [Firmware](#firmware)).
   - `system_profiler SPBluetoothDataType` → `State: On`.
   - `ioreg -c IntelBTUnified -r` → el plugin de Lilu está activo (`VersionInfo`).

### Boot-args

| Argumento | Efecto |
|---|---|
| `-ibtoff` | Desactiva el plugin (parches). También valen `-ibtcompatoff` y `-btlfxoff`. |
| `-ibtupatchoff` | Desactiva solo la parte IntelBTPatcher (el hook HCI que envía la dirección BLE aleatoria). Necesario con el `BTLEAdvFixup` de ForbiddenItlwm (ver abajo). |
| `-ibtubluetooloff` | Desactiva solo la parte BlueToolFixup (los parches de `BlueTool`/`bluetoothd` y el desalojo antes del pagein). En macOS 12+ el Bluetooth de terceros no funciona sin esos parches: úsalo solo para diagnóstico o si otro kext los aplica. |
| `-ibtdbg` | Log de depuración (`-ibtcompatdbg`, `-btlfxdbg`). |
| `-ibtbeta` | Permite macOS más nuevo que el máximo declarado (`-ibtcompatbeta`, `-btlfxbeta`). |
| `-btlfxboardid` | Parchea el board‑id en `BlueTool`/`bluetoothd` (macOS 14+). |
| `-btlfxallowanyaddr` | Salta el chequeo de «dirección igual a la del módulo interno» (macOS 12.4+). |
| `-btlfxnvramcheck` | Salta el chequeo de NVRAM del controlador interno, en lugar de poner las variables de NVRAM del paso 4 (macOS 14 o anterior; se ignora desde macOS 15). |
| `-btlfxa2dpcheck` | Desde 1.3.1, desactivado por defecto. Parchea `bluetoothd` para que los auriculares Apple (AirPods, Beats…) que conectan sin sonido puedan iniciar A2DP ([#462](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/issues/462)). Experimental, ver abajo. |
| `-ibtnoevict` | No desaloja las páginas parcheadas antes de un pagein (ver abajo). Solo para diagnóstico: vuelve el bucle de crashes de `bluetoothd`. |
| `-ibtnorevalidate` | No valida las páginas parcheadas con sus bytes originales (ver abajo). Solo para diagnóstico: deja a `bluetoothd` expuesto a las muertes por «Code Signature Invalid» que se describen abajo. |

### Con ForbiddenItlwm (AirDrop)

El `BTLEAdvFixup.kext` de [ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm) engancha la misma función que la parte
IntelBTPatcher (`IOUSBHostDevice::deviceRequest`), y Lilu entra en pánico si dos plugins enganchan la misma función. Para usar los dos:

- Añade `-ibtupatchoff`: `BTLEAdvFixup` se encarga de lo que hacía esa parte. Añade también los flags del propio ForbiddenItlwm:
  desde ForbiddenItlwm 0.7.0 solo `-btleadv`, porque su conjunto `-itlawdl…` viene activado por defecto; las versiones anteriores
  necesitan el conjunto entero (ver su [BOOT-FLAGS](https://github.com/retropineaple/ForbiddenItlwm/blob/main/docs/BOOT-FLAGS.md)).
- En `Kernel → Add`, pon `IntelBTUnified.kext` antes de `BTLEAdvFixup.kext`. `BTLEAdvFixup` tiene que cargarse después de los
  parches de BlueToolFixup, que aplica este kext.
- Tras reiniciar, `ioreg -l -w0 -d1 | grep '"BTLEAdvHookRouted'` tiene que dar `1`.
- AirDrop además necesita que el Mac esté conectado a una red Wi-Fi (uno de los problemas conocidos de ForbiddenItlwm); Ethernet
  puede seguir siendo la conexión principal. En este Mac, solo con Ethernet, el iPad aparecía pero todos los envíos fallaban
  (`resolveFailure` en el log de `sharingd`).
- Antes de actualizar macOS, arranca una vez sin `-btleadv`. Si aun así la actualización falla, desactiva también `BTLEAdvFixup` y
  añade `-ibtubluetooloff` durante la actualización (la guía de ForbiddenItlwm pide lo mismo con `BlueToolFixup`).
- Usa `BTLEAdvFixup` 0.9.13 (ForbiddenItlwm v0.7.0-beta.4), 0.9.12 (v0.7.0-beta.3) o 0.9.11 (v0.7.0-beta.2). Desde la 0.9.13, apagar
  y encender el Bluetooth ya no hace que `bluetoothd` se reinicie solo
  ([ForbiddenItlwm #153](https://github.com/retropineaple/ForbiddenItlwm/issues/153)). La 0.9.9 (v0.7.0-beta.1) puede dar panic al
  arrancar si otro plugin de Lilu engancha `_apfs_vnop_verify` (`-btleadvnoapfs` lo evita a costa de su arreglo de APFS; la 0.9.11 lo
  corrige, [ForbiddenItlwm #121](https://github.com/retropineaple/ForbiddenItlwm/issues/121)), y la 0.9.8 puede dar panic al arrancar
  sin el boot-arg `keepsyms=1`. Desde la 0.9.8 también hace la protección de revalidación para `bluetoothd` (ver abajo). Su hook corre
  por fuera del de este kext (carga después en `Kernel → Add`) y le devuelve los bytes originales antes de llamarnos. Las dos
  protecciones funcionan juntas en este Mac desde el 2026-12-04 (0.9.11, 0.9.12 y luego 0.9.13) sin fallos de validación; ninguna ha tenido
  que actuar todavía (`Revalidations` 0), porque la máquina se apaga todos los días.

Probado con un Intel AX210 y macOS 26.7.3 (Tahoe), boot-args `debug=0x100 keepsyms=1 msgbuf=1048576 -ibtupatchoff -btleadv`:
la 1.3.1 desde el 2026-12-14 con ForbiddenItlwm 0.7.0-beta.4 y BTLEAdvFixup 0.9.13, sin sus dos flags nuevos (sin probar aquí:
`-btlfxa2dpcheck` necesita auriculares Apple, y el patrón de `-btlfxallowanyaddr` no está en el `bluetoothd` de 26.7.3). Antes: la
1.3.0 con esa misma pareja y con la 0.7.0-beta.3 y la 0.9.12; la 1.3.0b1 (el mismo código que la 1.3.0, en uso diario desde el
2026-12-03) con la 0.7.0-beta.2 y la 0.9.11; la 1.2.0 y la 1.3.0b1 con la 0.7.0-beta.1 y la 0.9.4. Arranca sin panic y `bluetoothd` sigue en marcha.
Los hooks de `BTLEAdvFixup` están activos, `awdl0` está levantada y el planificador de AirDrop de ForbiddenItlwm está encendido.
Los contadores de este kext se publican (`Evictions` 2 en los primeros minutos) y unos auriculares A2DP conectan. Con la 1.3.0b1,
AirDrop con un iPad funciona en los dos sentidos (un PDF de 1,2 MB en cada sentido, por AWDL). La 1.1.0 se probó
igual con ForbiddenItlwm 0.6.0-beta.4 (y su conjunto `-itlawdl…`). Otro usuario informa de que la 1.1.0 le funciona con un AX210
([#2](https://github.com/laguillo/IntelBTUnified/pull/2#issuecomment-7117792255)). La estabilidad a largo plazo aún no está
confirmada: cada kext esquiva a su manera el bucle de crashes de APFS que se describe más abajo (este desaloja páginas antes del
pagein, `BTLEAdvFixup` engancha `apfs_vnop_verify`), y los dos están activos a la vez. Desde la v0.7.0-beta.3, la guía de instalación
de ForbiddenItlwm dice que este kext (1.1.0 o posterior, con `-ibtupatchoff`, antes de `BTLEAdvFixup`) puede sustituir a
`IntelBluetoothFirmware` y `BlueToolFixup` ([ForbiddenItlwm #139](https://github.com/retropineaple/ForbiddenItlwm/issues/139)).

Nota sobre el emparejamiento BLE: el `INSTALL.md` de ForbiddenItlwm dice que IntelBTPatcher/IntelBTUnified trae el arreglo para emparejar
ratones y teclados BLE nuevos en Tahoe. **Este kext no lo tiene** (el IntelBTPatcher 2.5.0 de upstream tampoco). Con `BTLEAdvFixup` +
`-ibtupatchoff` ese arreglo lo pone `BTLEAdvFixup`; sin `BTLEAdvFixup`, un ratón o teclado BLE nuevo podría no terminar de emparejarse
en Tahoe ([OpenIntelWireless/IntelBluetoothFirmware#514](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/issues/514)).

### Bluetooth tras la suspensión

En la máquina de pruebas, desde el 2026-12-02, el Bluetooth deja de funcionar a menudo al despertar de la suspensión: `bluetoothd`
sigue en marcha, pero todos los comandos que envía al controlador fallan (`status=1205` en su log), y los dispositivos no conectan o
salen como conectados pero no suenan. Sigue pasando con ForbiddenItlwm 0.7.0-beta.4 y `BTLEAdvFixup` 0.9.13 (2026-12-14: uno de dos
despertares).

- Al despertar, el controlador desaparece del USB y vuelve (`hardware connection lost` en el log del kernel), y el driver de este
  kext le vuelve a cargar el firmware en unos 1,3 s. Esa parte se vio igual en un despertar bueno y en uno malo. La diferencia está
  dentro de `bluetoothd`: en uno malo no vuelve a conectarse al transporte USB y sigue enviando comandos al dispositivo que
  desapareció. Otro usuario con un AX210 informa del mismo patrón
  ([ForbiddenItlwm #138](https://github.com/retropineaple/ForbiddenItlwm/issues/138)).
- **Arreglo:** apaga y enciende el Bluetooth (Centro de control). Al apagarlo, el `bluetoothd` atascado se cae (`SIGBUS` en la
  guarda de su pila) y launchd arranca uno nuevo, que funciona hasta la siguiente suspensión. Ese informe de fallo es un efecto
  secundario, no el bucle de crashes de APFS que se describe más abajo.
- **Para evitarlo:** una app que apaga el Bluetooth antes de suspender y lo enciende al despertar, como
  [Bluesnooze](https://github.com/odlp/bluesnooze). Con el Bluetooth apagado durante la suspensión, `bluetoothd` monta el transporte
  USB de nuevo al despertar. Con `BTLEAdvFixup` 0.9.13, dos despertares seguidos salieron limpios (sin reinicio de `bluetoothd`, sin
  errores, los auriculares de vuelta 5–7 s después de despertar); de momento son solo dos. Con versiones anteriores de `BTLEAdvFixup`
  también funcionaba, mediante un reinicio de `bluetoothd` (reason 654) cada vez que se encendía el Bluetooth.
- También pasaba con la 1.2.0 y su firmware anterior, así que no es el firmware de la 1.3.0, y no pasaba del 2026-11-27 al 12-01,
  con la 1.1.0 y ForbiddenItlwm 0.6.0-beta.4. La causa no está establecida. ForbiddenItlwm tiene los problemas de Bluetooth al
  despertar entre sus problemas conocidos ([#133](https://github.com/retropineaple/ForbiddenItlwm/issues/133),
  [#138](https://github.com/retropineaple/ForbiddenItlwm/issues/138)). Si te pasa sin ForbiddenItlwm, abre un issue.

### AirPods: conectan pero sin sonido (se buscan probadores)

Los auriculares Apple con chips W1/H1/H2 (AirPods, AirPods Pro, Beats…) pueden conectarse a un controlador de terceros pero no reproducen
sonido: los controladores Intel no pasan el chequeo `HCI_Read_Clock` de Apple, así que `bluetoothd` aborta el arranque de A2DP en su
ruta de reconexión Fast-Connect
([IntelBluetoothFirmware#462](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/issues/462)). Con `-btlfxa2dpcheck`, el kext
parchea ese chequeo en `bluetoothd` para que siga la ruta de éxito. Viene del BlueToolFixup original
([commit 9fa6e54d85](https://github.com/acidanthera/BrcmPatchRAM/commit/9fa6e54d85), que aún no está en ninguna versión de BrcmPatchRAM)
y tiene el mismo nombre, así que una configuración escrita para el original sigue valiendo. Hay dos patrones: macOS 14 y posteriores, y
macOS 12/13.

**No está probado en hardware aquí**: la máquina de pruebas solo tiene unos auriculares que no están afectados. Para probarlo, añade
`-btlfxa2dpcheck` a los boot-args, reinicia y vuelve a conectar los auriculares. Para comprobar que se aplicó, ejecuta
`sudo dmesg | grep -i a2dp` (ver [Ver los logs del kernel](#ver-los-logs-del-kernel)): debería salir una línea que dice que el
workaround está activado y otra como `btlfx: patched /usr/sbin/bluetoothd: fast-connect A2DP gate (macOS 14+)` (o `(macOS 12/13)`). Si
el patrón no coincide con tu versión de macOS, la línea «patched» no aparece.

Con el fork BlueToolFixup-FixA2DP, en una máquina `-btlfxallowanyaddr` dejó inutilizable el hotspot del iPhone, y `-btlfxa2dpcheck` por
sí solo mantuvo los AirPods funcionando y el hotspot conectó
([ForbiddenItlwm#158](https://github.com/retropineaple/ForbiddenItlwm/issues/158)). Prueba `-btlfxa2dpcheck` sin `-btlfxallowanyaddr`, a
menos que necesites de verdad este último.

Para informar del resultado, abre un issue en <https://github.com/laguillo/IntelBTUnified/issues> con la versión y build de macOS
(`sw_vers`), el modelo de auriculares, si aparece la línea de `dmesg` y si hay sonido.

### Ver los logs del kernel

Los mensajes del kext no salen en `log show`; solo en `sudo dmesg`. El buffer por defecto (128 KB) se llena enseguida (con
ForbiddenItlwm, en unos 10 s); agrándalo con `sudo sysctl kern.msgbuf=1048576`, que dura hasta el siguiente arranque (en macOS
26.7.3 el boot-arg `msgbuf` no tiene efecto). Busca `ibt`, `ibtp`, `btlfx` e `IntelFirmware`. La línea `start (IntelBTPatcher=1 BlueToolFixup=1)`
indica qué partes están activas. Deberías ver `ibtp: routed __ZN15IOUSBHostDevice13deviceRequest…` (salvo con `-ibtupatchoff`)
y líneas `btlfx: patched /usr/sbin/bluetoothd: …` (salvo con `-ibtubluetooloff`).

Las protecciones también llevan contadores en el servicio de registro del plugin, para comprobarlas sin `sudo dmesg`:

```sh
ioreg -rc IntelBTUnified | grep -E '"(PatchedPages|Evictions|Revalidations|RevalidationFailures)"'
```

`PatchedPages` es el número de páginas parcheadas registradas; `Evictions`, las páginas desalojadas antes de un pagein; `Revalidations`,
las páginas validadas otra vez con los parches puestos y comprobadas con sus bytes originales; `RevalidationFailures`, las que aun así
no pasaron la validación. Se actualizan cuando cambian, así que pueden no aparecer hasta el primer evento.

## Compilar

Solo hacen falta las **Command Line Tools** (sin Xcode), `git`, `python3` y `make`.

```sh
make deps                          # clona MacKernelSDK y Lilu (commits fijados en el Makefile) en deps/
make FW="ibt-0041-*"               # solo firmware del AX210 → build/IntelBTUnified.kext
make FW="ibt-0040-0041.* ibt-1040-0041.*"   # solo firmware del AX211
make clean; make                   # todos los firmwares
make DEBUG=1                       # con DBGLOG
make dist                          # genera dist/IntelBTUnified-<versión>-{AX210-AX211,full}.zip
```

Haz `make clean` al cambiar `FW`. Para elegir otro firmware, `FW` acepta patrones glob separados por espacios
(`ls fw/` muestra los ficheros; el nombre `ibt-XXXX-YYYY` sale del log: `Found device firmware …`).

## Qué cambia respecto a los originales

- **Parche HCI (IntelBTPatcher):** solo actúa sobre comandos HCI de controladores Intel de `devices.txt` (antes inspeccionaba las
  peticiones de *cualquier* dispositivo USB); la dirección aleatoria BLE se genera por arranque (antes era una constante igual en todas
  las máquinas); se validan longitudes (underflow en `wLength - 3`); estado atómico; sin fuga del descriptor; eliminado el soporte de macOS ≤ 11. El comando HCI extra (dirección aleatoria) ahora espera como máximo 1 s aunque la petición original
  no tuviera límite.
- **Parches de `bluetoothd`/`BlueTool` (BlueToolFixup):** los mismos, y cada uno deja una línea en el log la primera vez que se aplica,
  de modo que un patrón que deje de coincidir tras actualizar macOS se nota en lugar de fallar en silencio.
- **Bucle de crashes de `bluetoothd` (el Bluetooth se enciende y apaga solo):** los parches se escriben en la caché de páginas del
  archivo, y `bluetoothd`/`BlueTool` están comprimidos en el volumen de sistema sellado en bloques de 64 KB cuyo hash APFS comprueba
  en cada pagein. Con una página parcheada en memoria y una vecina del mismo bloque desalojada, el pagein falla
  (`compressed data hash mismatch`), `bluetoothd` muere con `SIGBUS` y launchd lo reinicia una y otra vez. El BlueToolFixup original
  tiene el mismo problema. Ahora el kext engancha `vnode_pagein` y antes desaloja las páginas parcheadas del bloque; se vuelven a leer
  y a parchear cuando se usan.
- **«Code Signature Invalid» en `bluetoothd` (nuevo, no reproducido aquí):** macOS puede volver a validar la firma de una página de
  `bluetoothd` que sigue en memoria con los parches puestos; los bytes no cuadran con la firma y macOS mata a `bluetoothd` con
  «Code Signature Invalid» (Invalid Page), una y otra vez. Pasa tras muchas horas encendido. Lo encontró ForbiddenItlwm
  ([#62](https://github.com/retropineaple/ForbiddenItlwm/issues/62)): en los informes de un usuario, 5 de 20 muertes eran en páginas de
  BlueToolFixup, que son los mismos parches que aplica este kext; `BTLEAdvFixup` lo arregló en 0.9.8. Ahora el kext guarda los bytes
  originales de cada página parcheada de `BlueTool`/`bluetoothd`; si una página registrada llega a validarse con exactamente los bytes
  parcheados, se valida con sus bytes originales y después se vuelve a parchear. Es un problema distinto del bucle de `SIGBUS` de APFS
  de arriba (que se arregla desalojando páginas antes del pagein) y las dos protecciones se complementan. `-ibtnorevalidate`
  desactiva solo esta.
- **Driver de firmware:** fuga de un `IOMemoryDescriptor` en cada escritura bulk correcta; caminos de error de `start()` (PMstop, cierre
  del dispositivo, `stop(this)` incorrecto); referencia perdida en `fw_name`; generación del chip según `devices.txt`; el tamaño del
  firmware descomprimido se guarda al empaquetar en vez de suponer 4×; se quita el `_start`/`_stop` propio, que pisaba los de `libkmod`.
- **Empaquetado:** un solo bundle y un solo `Info.plist` generado; compilación reproducible sin Xcode.

## Estructura

```
devices.txt           tabla de chips (fuente de verdad)
src/IntelBTUnified.cpp  plugin de Lilu: parche HCI + parches de bluetoothd/BlueTool
src/driver/           driver IOKit y protocolo Intel (Gen1/2/3), derivado de IntelBluetoothFirmware
fw/                   firmwares .sfi/.ddc (Linux linux-firmware, licencia en licenses/)
scripts/              generadores de Devices.h, Info.plist, FwBinary.cpp y kmod_info
Makefile              compilación con clang + MacKernelSDK + cabeceras de Lilu
```

## Créditos y licencia

- [IntelBluetoothFirmware / IntelBTPatcher](https://github.com/OpenIntelWireless/IntelBluetoothFirmware) — zxystd y OpenIntelWireless (GPL‑3.0).
- [BlueToolFixup](https://github.com/acidanthera/BrcmPatchRAM) — Dhinak G y acidanthera.
- [Lilu](https://github.com/acidanthera/Lilu) y [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) — acidanthera.
- Firmwares Intel: redistribuibles bajo [`licenses/iwlwifi-firmware.txt`](licenses/iwlwifi-firmware.txt); los del AX210 y el AX200, que vienen
  de linux-firmware, bajo [`licenses/LICENCE.ibt_firmware`](licenses/LICENCE.ibt_firmware), con los mismos términos.

Este proyecto se distribuye bajo **GPL‑3.0‑only** ([`LICENSE`](LICENSE)), heredada de los proyectos originales.
Cada fichero fuente conserva su cabecera de autoría original.
