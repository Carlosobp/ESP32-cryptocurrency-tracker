// Struct para los botones direccionales simples (B1, B2, B4, B5).
// Vive en su propio header a proposito: Arduino IDE auto-genera los
// prototipos de funciones y los inserta ANTES de cualquier codigo del
// sketch, incluso antes de structs definidos mas abajo en el mismo .ino.
// Al estar en un #include, este struct queda disponible desde el principio
// y evita el error "BotonSimple was not declared in this scope".
#ifndef BOTONES_H
#define BOTONES_H

struct BotonSimple {
  int pin;
  bool estadoEstable;
  bool lecturaAnterior;
  unsigned long tiempoCambio;
};

#endif
