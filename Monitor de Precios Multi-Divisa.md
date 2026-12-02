Monitor de Precios Multi-Divisa y Criptomonedas (ESP32 + TFT GC9A01)



📌 Descripción General

╭───────────────────────────────────────────────────────────────────────╮

│Monitor de Precios TFT es un sistema embebido diseñado sobre la	│

│plataforma ESP32-WROOM-32 que despliega en tiempo real la cotización	│

│de divisas fiables y criptomonedas en una pantalla redonda de color	│

│TFT GC9A01 (240x240 px). El dispositivo utiliza conectividad Wi-Fi	│

│para consultar datos financieros actualizados e incluye una interfaz	│

│física interactiva mediante una botonera táctil de 5 direcciones	│

│(D-Pad + Select).							│

╰───────────────────────────────────────────────────────────────────────╯



🛠️ Especificaciones Técnicas y Hardware

╭───────────────────────────────────────────────────────────────────────╮

│Controlador: ESP32-WROOM-32 (Dual-Core @ 240 MHz, 4 MB Flash).		│

│									│

│Pantalla: TFT LCD Redondo 1.28" (Controlador GC9A01, resolución 240x240│

│ píxeles, interfaz SPI).						│

│									│

│Control de Navegación: Botonera física de 5 pulsadores vía entradas	│

│ GPIO:									│

│	B1 (GPIO 27): Izquierda						│

│	B2 (GPIO 26): Arriba						│

│	B3 (GPIO 32): Select / Enter / Cambio de modo de vista		│

│	B4 (GPIO 25): Abajo						│

│	B5 (GPIO 33): Derecha						│

│									│

│Librerías Principales: TFT\_eSPI (renderizado gráfico y manejo de	│

│ pantalla SPI).							│

╰───────────────────────────────────────────────────────────────────────╯



Driver

* https://www.silabs.com/software-and-tools/usb-to-uart-bridge-vcp-drivers?tab=downloads



Placa de desarrollo Arduino IDE

* ESP32 Dev Module



Conexión de la pantalla

&#x09;┌───────┬───────────────┬───────┐

&#x09;│TFT Pin│    Función	│ ESP32	│	(GC9A01)	Pin en el 	Nombre de 	Descripción

&#x09;│GC9A01 │		│ GPIO 	│			ESP32 (GPIO)	Función SPI

&#x09;├───────┼───────────────┼───────┤

&#x09;│  VCC	│  Alimentación	│  3V3	│	VCC		3.3V		Alimentación	Voltaje de alimentación (3.3 Voltios).

&#x09;├───────┼───────────────┼───────┤

&#x09;│  GND	│     Tierra	│  GND	│	GND		GND		Tierra		Conexión a tierra común.

&#x09;├───────┼───────────────┼───────┤

&#x09;│  SCL	│   Reloj SPI	│GPIO18	│	SCL		GPIO 18		TFT\_SCLK	Reloj de la comunicación SPI (VSPI Clock).

&#x09;├───────┼───────────────┼───────┤

&#x09;│  SDA	│   Datos SPI	│GPIO23	│	SDA		GPIO 23		TFT\_MOSI	Salida de datos del ESP32 a la pantalla.

&#x09;├───────┼───────────────┼───────┤

&#x09;│  DC	│Datos/comandos	│GPIO21	│	DC / RS		GPIO 21		TFT\_DC		Selección de Datos / Comando (Data/Command).

&#x09;├───────┼───────────────┼───────┤

&#x09;│  CS	│ Selección de	│GPIO5	│	CS		GPIO 5		TFT\_CS		Selección de Chip (Chip Select).

&#x09;│	│   pantalla	│	│

&#x09;├───────┼───────────────┼───────┤

&#x09;│RST/RES│    Reinicio	│GPIO22	│	RES / RST	GPIO 22		TFT\_RST		Reset del display.

&#x09;└───────┴───────────────┴───────┘





Botones de navegación

&#x09;GPIO27	—	←

&#x09;GPIO26	—	↑

&#x09;GPIO32	—	Select

&#x09;GPIO25	—	↓

&#x09;GPIO33	—	→

&#x09;GND	—	GND

