/*
  ============================================================================
  ESP32-WROOM-32 + TFT GC9A01 240x240 redondo - Monitor de Precios
  ============================================================================
  Version con 5 botones fisicos (D-pad + select), red WiFi configurable
  desde el propio dispositivo, y edicion de cantidades del portafolio
  mediante un teclado numerico en pantalla.


  Requiere que tu User_Setup.h de TFT_eSPI ya tenga:
    GC9A01_DRIVER, TFT_WIDTH 240, TFT_HEIGHT 240
    TFT_MOSI 23, TFT_SCLK 18, TFT_CS 5, TFT_DC 21, TFT_RST 22


  MONEDAS: Dolar, Euro, BTC, ETH, TRX (Tron), DOGE, XNO (Nano)
    - Dolar y Euro se muestran en PESOS MEXICANOS (MXN)
    - Las criptomonedas se muestran en DOLARES (USD) por defecto


  BOTONES (B1 izquierda ... B5 derecha, fisicamente en ese orden):
    B1 (GPIO27) -> IZQUIERDA
    B2 (GPIO26) -> ARRIBA
    B3 (GPIO32) -> SELECT / ENTER
    B4 (GPIO25) -> ABAJO
    B5 (GPIO33) -> DERECHA


  CARRUSEL PRINCIPAL:
    - Izquierda/Derecha -> cambia de MONEDA (USD..XNO), y en los extremos
      pasa a "Todas las monedas" y luego a "Config" (ciclico). El tipo de
      pantalla (precio/grafico/monto) se conserva al cambiar de moneda.
    - Arriba/Abajo      -> cambia el TIPO de pantalla para la moneda
      actual: Precio <-> Grafico <-> Monto (no aplica en Todas las
      monedas ni en Config)
    - B3 largo en Precio (sobre una cripto) -> muestra su precio en MXN
      mientras se mantiene presionado
    - B3 largo en Monto -> entra en modo edicion de esa cantidad

  TODAS LAS MONEDAS:
    - B3 corto cicla: Precios (USD) -> Precios (MXN) -> Total -> ...

  CONFIGURACION:
    - Pantalla "Config" (icono de engranaje): B3 entra al menu real
    - Menu: Red WiFi / Memoria / boton (salir). Arriba/Abajo mueve el
      cursor, B3 confirma la fila resaltada
    - Red WiFi: lista de redes guardadas (siempre visibles) y detectadas
      sin guardar. B3 largo sobre una guardada -> confirmar borrado.
      Izquierda regresa al menu
    - Teclado de contraseña: dos paginas (letras/numeros, simbolos), sin
      scroll horizontal. B3 largo sobre una letra la escribe en mayuscula


  MODO EDICION DE MONTO (teclado numerico en pantalla):
    - Se navega la cuadricula 3x4 con Izquierda/Arriba/Abajo/Derecha
    - B3 confirma la tecla resaltada (agrega el digito/punto, o si es la
      tecla de flecha de "enter", guarda la cantidad y sale)
    - La cantidad editada se guarda en NVS (persiste tras apagar/reiniciar)


  Librerias necesarias (Arduino IDE > Administrador de Librerias):
    - TFT_eSPI, ArduinoJson
    - WiFi, HTTPClient, WiFiClientSecure, Preferences (incluidas con el core)
  ============================================================================
*/


#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <SPI.h>
#include <Preferences.h>
#include <time.h>
#include <math.h>
#include "botones.h"
#include "dollar_icon.h"
#include "euro_icon.h"
#include "bitcoin_icon.h"
#include "ethereum_icon.h"
#include "tron_icon.h"
#include "dogecoin_icon.h"
#include "nano_icon.h"
#include "gear_icon.h"


#define ICON_SIZE 64


// ============================================================================
// CONFIGURACION
// ============================================================================


// Pines de los 5 botones (todos INPUT_PULLUP, activos en LOW)
#define BTN_LEFT   27
#define BTN_UP     26
#define BTN_SELECT 32
#define BTN_DOWN   25
#define BTN_RIGHT  33


const unsigned long DEBOUNCE_MS     = 30;
const unsigned long LONG_PRESS_MS   = 600;
const unsigned long UPDATE_INTERVAL_MS = 15UL * 60UL * 1000UL; // 15 minutos


TFT_eSPI tft = TFT_eSPI();
Preferences prefs;


// Centro de la pantalla redonda 240x240
const int CX = 120;
const int CY = 120;


// ============================================================================
// DEFINICION DE MONEDAS
// ============================================================================
enum { CUR_USD = 0, CUR_EUR, CUR_BTC, CUR_ETH, CUR_TRX, CUR_DOGE, CUR_XNO, NUM_MONEDAS };


struct Moneda {
  const char* nombre;
  const char* simbolo;
  uint16_t    color;
  bool        esCripto;
  const char* idCoingecko;
  const uint16_t* icono;
};


Moneda monedas[NUM_MONEDAS] = {
  { "USD",  "$",    tft.color565(0, 180, 90),    false, nullptr,    dollar_icon    },
  { "EUR",  "EUR",  tft.color565(0, 90, 200),    false, nullptr,    euro_icon      },
  { "BTC",  "BTC",  tft.color565(247, 147, 26),  true,  "bitcoin",  bitcoin_icon   },
  { "ETH",  "ETH",  tft.color565(98, 126, 234),  true,  "ethereum", ethereum_icon  },
  { "TRX",  "TRX",  tft.color565(230, 20, 20),   true,  "tron",     tron_icon      },
  { "DOGE", "DOGE", tft.color565(194, 151, 45),  true,  "dogecoin", dogecoin_icon  },
  { "XNO",  "XNO",  tft.color565(74, 144, 217),  true,  "nano",     nano_icon      }
};


// ============================================================================
// ESTADO / DATOS EN CACHE
// ============================================================================
const int GRAPH_POINTS = 15;


float precioActualUSD[NUM_MONEDAS];
float precioActualMXN[NUM_MONEDAS];
float grafico[NUM_MONEDAS][GRAPH_POINTS];
float precioHace15Dias[NUM_MONEDAS];
bool  datosValidos[NUM_MONEDAS]  = { false, false, false, false, false, false, false };
bool  graficoValido[NUM_MONEDAS] = { false, false, false, false, false, false, false };


unsigned long lastFullUpdate = 0;


enum Modo { MODO_PRECIO, MODO_GRAFICO, MODO_MONTO, MODO_AJUSTES,
            MODO_AJUSTES_MENU, MODO_WIFI_LISTA, MODO_WIFI_PASSWORD, MODO_WIFI_BORRAR,
            MODO_MEMORIA, MODO_LISTA, MODO_AGREGAR_MONEDA, MODO_AGREGAR_MONEDA_MONTO,
            MODO_BORRAR_MONEDA };
Modo modoActual = MODO_PRECIO;


int monedaIndex = 0;
int graficoIndex = 0;
int montoIndex = 0;
bool mostrarMXNenCripto = false;

// Ventana "Lista" del carrusel: SELECT cicla 0 = Cantidad, 1 = Precios
// (USD), 2 = Precios (MXN), 3 = Total (montos del portafolio)
int listaEstado = 0;

// ----------------------------------------------------------------------
// Monedas extra agregadas por el usuario (solo visibles en Cantidad,
// Precio (USD/MXN) y Total -- no entran al carrusel principal de monedas)
// ----------------------------------------------------------------------
struct MonedaExtra {
  char ticker[8];
  char idCoingecko[32]; // solo se usa si esCripto == true
  float tenencia;
  float precioUSD;      // para fiat, se deja igual a precioMXN (no aplica "precio en USD")
  float precioMXN;
  bool datosValidos;
  bool esCripto;
};
const int MAX_MONEDAS_EXTRA = 3; // limitado por espacio en la pantalla redonda
MonedaExtra monedasExtra[MAX_MONEDAS_EXTRA];
int totalMonedasExtra = 0;
MonedaExtra monedaPendiente; // en proceso de agregarse, aun no confirmada

// Reordena las monedas extra para que las fiat queden siempre antes que
// las cripto, sin importar el orden en que se agregaron (particion
// estable: conserva el orden relativo dentro de cada grupo).
void reordenarMonedasExtra() {
  MonedaExtra temp[MAX_MONEDAS_EXTRA];
  int pos = 0;
  for (int i = 0; i < totalMonedasExtra; i++) {
    if (!monedasExtra[i].esCripto) temp[pos++] = monedasExtra[i];
  }
  for (int i = 0; i < totalMonedasExtra; i++) {
    if (monedasExtra[i].esCripto) temp[pos++] = monedasExtra[i];
  }
  for (int i = 0; i < totalMonedasExtra; i++) monedasExtra[i] = temp[i];
}

// Seleccion de moneda dentro de la pantalla Cantidad (indice combinado:
// 0..NUM_MONEDAS-1 = fijas, NUM_MONEDAS.. = extra): -1 = nada
// seleccionado (Arriba/Abajo aun no se han usado desde que se entro a la
// pantalla). Con una moneda resaltada: mantener SELECT abre la pantalla
// de monto para editarla; doble clic de SELECT abre la confirmacion de
// borrado (solo si es una moneda extra, las fijas no se pueden borrar).
int monedaSeleccionada = -1;
unsigned long ultimoClicListaMillis = 0;
const unsigned long DOBLE_CLIC_MS = 400;
int listaScrollFila = 0; // fila (virtual) que aparece arriba en la ventana visible

// Pantalla de confirmacion "Borrar moneda?" (mismos mecanismos que
// "Borrar red?" en la lista de WiFi)
int monedaABorrar = -1;   // indice en monedasExtra[] pendiente de borrar
int borrarMonedaCursor = 1; // 0 = boton check (borrar), 1 = boton cancelar


// Codigos ISO de monedas fiat que soporta la API de tipo de cambio
// (Frankfurter/BCE) que ya usa la app para USD y EUR. Si el usuario
// escribe uno de estos codigos en "Agregar moneda", se resuelve como
// moneda fiat en vez de buscarla como criptomoneda.
const char* MONEDAS_FIAT_SOPORTADAS[] = {
  "AUD", "BGN", "BRL", "CAD", "CHF", "CNY", "CZK", "DKK", "GBP", "HKD",
  "HUF", "IDR", "ILS", "INR", "ISK", "JPY", "KRW", "MYR", "NOK", "NZD",
  "PHP", "PLN", "RON", "SEK", "SGD", "THB", "TRY", "ZAR"
};
const int TOTAL_MONEDAS_FIAT_SOPORTADAS =
    sizeof(MONEDAS_FIAT_SOPORTADAS) / sizeof(MONEDAS_FIAT_SOPORTADAS[0]);

bool esCodigoFiatSoportado(const char* codigo) {
  for (int i = 0; i < TOTAL_MONEDAS_FIAT_SOPORTADAS; i++) {
    if (strcmp(codigo, MONEDAS_FIAT_SOPORTADAS[i]) == 0) return true;
  }
  return false;
}


// Revisa si el texto ya corresponde a una moneda existente: las 7 fijas,
// MXN (la app ya esta denominada en pesos, no tiene sentido "agregarlo"),
// o cualquier moneda extra ya agregada por el usuario.
bool monedaYaExiste(const char* ticker) {
  if (strcmp(ticker, "MXN") == 0) return true;
  for (int i = 0; i < NUM_MONEDAS; i++) {
    if (strcmp(ticker, monedas[i].nombre) == 0) return true;
  }
  for (int i = 0; i < totalMonedasExtra; i++) {
    if (strcmp(ticker, monedasExtra[i].ticker) == 0) return true;
  }
  return false;
}


// ----------------------------------------------------------------------
// Pantalla "Agregar moneda": teclado de solo letras mayusculas
// ----------------------------------------------------------------------
// \x03 = borrar (<-), \x04 = aceptar (busca la moneda escrita),
// \x05 = cancelar (X). El boton fisico IZQUIERDA tambien cancela en
// cualquier momento (ver accionIzquierda).
// Todas las filas tienen el mismo ancho fijo (7 columnas) usando ' ' como
// relleno en vez de centrar cada fila por separado -- asi Arriba/Abajo
// se mueve por columna absoluta y cae en una posicion predecible.
const char* TECLADO_AGREGAR[] = {
  "ABCDEFG",
  "HIJKLMN",
  "OPQRSTU",
  " VWXYZ ",
  "  \x03\x04\x05  "
};
const int TECLADO_AGREGAR_FILAS = sizeof(TECLADO_AGREGAR) / sizeof(TECLADO_AGREGAR[0]);
const int TECLADO_AGREGAR_COLUMNAS = 7;

char nuevaMonedaBuffer[8] = "";
int nuevaMonedaLen = 0;
int agCursorFila = 0;
int agCursorCol = 0;

// Teclado numerico para capturar el monto de la moneda recien agregada
// (independiente del teclado de edicion de montos existente). El boton
// fisico IZQUIERDA cancela en cualquier momento, igual que en el
// teclado de letras de arriba.
const char TECLADO_MONTO_NUEVO[4][4] = {
  { '7', '8', '9', '\x03' },
  { '4', '5', '6', '\x04' },
  { '1', '2', '3', '\x05' },
  { ' ', '0', '.', ' ' }
};
char nuevoMontoBuffer[16] = "";
int nuevoMontoLen = 0;
int nmCursorFila = 0;
int nmCursorCol = 0;

// Esta pantalla de monto se comparte entre "agregar moneda nueva" y
// "editar el monto de una moneda existente" (fija o extra). Cuando
// modoEdicionActiva es true, indiceEnEdicion tiene el indice combinado
// (0..NUM_MONEDAS-1 = fija, NUM_MONEDAS.. = extra) de la moneda que se
// esta editando; al aceptar se actualiza esa moneda en vez de agregar
// una nueva.
bool modoEdicionActiva = false;
int indiceEnEdicion = -1;

// Recuerda que tipo de ventana (precio/grafico/monto) estaba activo antes
// de salir al carrusel de "Todas las monedas" o "Config", para poder
// regresar a ese mismo tipo al completar una vuelta completa.
Modo modoAntesDeCarrusel = MODO_PRECIO;


// Fila seleccionada dentro de la pantalla de ajustes: 0 = "Red WiFi",
// 1 = "Memoria", 2 = boton ✔ (salir)
int ajustesFila = 0;


// ----------------------------------------------------------------------
// Redes WiFi guardadas (persisten en NVS) y redes detectadas sin guardar
// ----------------------------------------------------------------------
struct RedGuardada {
  String ssid;
  String password;
};
const int MAX_REDES_GUARDADAS = 10;
RedGuardada redesGuardadas[MAX_REDES_GUARDADAS];
int totalRedesGuardadas = 0;
bool redGuardadaEnRango[MAX_REDES_GUARDADAS];

struct RedEscaneada {
  String ssid;
  int32_t rssi;
  wifi_auth_mode_t auth;
};
const int MAX_OTRAS_REDES = 15;
RedEscaneada otrasRedes[MAX_OTRAS_REDES];
int totalOtrasRedes = 0;
int wifiSeleccionadoOtra = -1; // indice en otrasRedes[] pendiente de password

// Pantalla de confirmacion "Borrar red?" (mantener SELECT sobre una red
// guardada en la lista)
int wifiRedABorrar = -1; // indice en redesGuardadas[] pendiente de borrar
int borrarCursor = 1;    // 0 = boton check (borrar), 1 = boton cancelar; empieza en cancelar por seguridad

Preferences prefsRedes;
Preferences prefsMonedas;

bool wifiEscaneando = false;
bool wifiBlinkEstado = true;
unsigned long wifiBlinkTimer = 0;

// Filas visuales de la pantalla de lista (encabezados + redes + boton OK)
enum TipoFilaWifi { FILA_HEADER_GUARDADAS, FILA_HEADER_OTRAS, FILA_RED_GUARDADA, FILA_RED_OTRA };
struct FilaWifiVisual {
  TipoFilaWifi tipo;
  int indiceRed;
};
const int MAX_FILAS_VISUALES = 2 + MAX_REDES_GUARDADAS + MAX_OTRAS_REDES + 1;
FilaWifiVisual filasVisuales[MAX_FILAS_VISUALES];
int totalFilasVisuales = 0;
int wifiListaCursorVisual = 0;
int wifiListaScrollFila = 0;


// ----------------------------------------------------------------------
// Teclado en pantalla para introducir la contraseña WiFi
// ----------------------------------------------------------------------
// Dos paginas fijas, sin scroll horizontal: letras+numeros y simbolos.
// Sentinelas de control embebidos en las celdas "vacias" al final de una
// fila, igual que antes:
//   \x01 = mayus/bloq mayus   \x03 = borrar (<-)
//   \x04 = aceptar (check)    \x05 = cancelar (X)
//   \x06 = ir a pagina de simbolos (&*)
//   \x07 = ir a pagina de letras/numeros (ab)
// No hay tecla de espacio: las contraseñas no admiten espacios.
const char* PAGINA_LETRAS[] = {
  "abcdefg",
  "hijklmn",
  "opqrstu",
  "vwxyz01",
  "2345678",
  "9\x03\x01\x06\x04\x05"   // 9, borrar, mayus, ir a simbolos, aceptar, cancelar
};
const int PAGINA_LETRAS_FILAS = sizeof(PAGINA_LETRAS) / sizeof(PAGINA_LETRAS[0]);

const char* PAGINA_SIMBOLOS[] = {
  "!@#$%^&*",
  "()-_=+[]",
  "{}:;'\",.",
  "<>/?\\|~`",
  "\x03\x07\x04\x05",       // borrar, ir a letras, aceptar, cancelar
  ""                         // fila sin usar
};
const int PAGINA_SIMBOLOS_FILAS = sizeof(PAGINA_SIMBOLOS) / sizeof(PAGINA_SIMBOLOS[0]);

const int TECLADO_CELL_W = 28; // mismo ancho de celda en ambas paginas

int pwPagina = 0; // 0 = letras/numeros, 1 = simbolos
int pwCursorFila = 0;
int pwCursorCol = 0;
// Estado de mayusculas del teclado: sin mayus, un solo caracter (Mayus),
// o bloqueado (Bloq Mayus). Ciclan en ese orden al presionar la tecla shift.
enum EstadoMayus { MAYUS_OFF = 0, MAYUS_UNA_VEZ = 1, MAYUS_BLOQUEADO = 2 };
int pwMayusEstado = MAYUS_OFF;

char passwordBuffer[64] = "";
int passwordLen = 0;


// ============================================================================
// PORTAFOLIO
// ============================================================================
float tenencias[NUM_MONEDAS] = {
  0.0f, 0.0f,
  0.36181215f,
  0.00999489f,
  100.0f,
  100.0f,
  12.78389300f
};


int decimalesTenencia[NUM_MONEDAS] = { 2, 2, 8, 8, 0, 0, 8 };


// ============================================================================
// PERSISTENCIA DE CANTIDADES (NVS via Preferences)
// ============================================================================
String claveMoneda(int idx) {
  return "c" + String(idx);
}


void cargarTenenciasGuardadas() {
  prefs.begin("portafolio", false);
  for (int i = 0; i < NUM_MONEDAS; i++) {
    String clave = claveMoneda(i);
    if (prefs.isKey(clave.c_str())) {
      tenencias[i] = prefs.getFloat(clave.c_str(), tenencias[i]);
    }
  }
}


void guardarTenencia(int idx, float valor) {
  tenencias[idx] = valor;
  prefs.putFloat(claveMoneda(idx).c_str(), valor);
}


// ============================================================================
// MENSAJES / WIFI / HORA
// ============================================================================
void mostrarMensaje(const char* line1, const char* line2 = "") {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(4);
  tft.drawString(line1, CX, CY - 15);
  if (strlen(line2) > 0) {
    tft.setTextFont(2);
    tft.drawString(line2, CX, CY + 20);
  }
}


void conectarWiFi() {
  mostrarMensaje("Conectando", "WiFi...");
  WiFi.mode(WIFI_STA);


  // Primero, las redes guardadas por el usuario desde el menu de WiFi
  // (mas probable que sean las que esta usando actualmente)
  for (int i = 0; i < totalRedesGuardadas; i++) {
    Serial.printf("[WiFi] Intentando conectar a red guardada: %s\n", redesGuardadas[i].ssid.c_str());
    WiFi.begin(redesGuardadas[i].ssid.c_str(), redesGuardadas[i].password.c_str());


    unsigned long inicio = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - inicio < 20000) {
      delay(300);
      Serial.print(".");
    }


    if (WiFi.status() == WL_CONNECTED) {
      Serial.println("\n[WiFi] Conectado exitosamente!");
      Serial.print("[WiFi] IP: ");
      Serial.println(WiFi.localIP());
      return;
    }
    Serial.println("\n[WiFi] Fallo esta red, probando la siguiente...");
  }


  Serial.println("[WiFi] Error: No se pudo conectar a ninguna red guardada.");
}


void sincronizarHora() {
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  Serial.print("[NTP] Sincronizando hora");
  struct tm timeinfo;
  int intentos = 0;
  while (!getLocalTime(&timeinfo) && intentos < 20) {
    Serial.print(".");
    delay(500);
    intentos++;
  }
  Serial.println();
}


void formatearFecha(time_t t, char* out, size_t n) {
  struct tm* ti = gmtime(&t);
  strftime(out, n, "%Y-%m-%d", ti);
}


// ============================================================================
// HTTP GET
// ============================================================================
String httpGet(const String& url, int timeoutMs = 15000) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[http] WiFi no conectado, abortando.");
    return "";
  }
  WiFiClientSecure client;
  client.setInsecure();


  HTTPClient http;
  http.begin(client, url);
  http.setTimeout(timeoutMs);
  http.setConnectTimeout(10000);


  Serial.print("[http] GET ");
  Serial.println(url);


  int code = http.GET();
  Serial.print("[http] Codigo: ");
  Serial.println(code);


  String payload = "";
  if (code == 200) {
    payload = http.getString();
  } else {
    Serial.print("[http] Error: ");
    Serial.println(http.getString());
  }
  http.end();
  return payload;
}


// ============================================================================
// FETCH DE DATOS
// ============================================================================
bool actualizarPreciosCripto() {
  String url = "https://api.coingecko.com/api/v3/simple/price"
               "?ids=bitcoin,ethereum,tron,dogecoin,nano&vs_currencies=usd,mxn";
  String payload = httpGet(url);
  if (payload.length() == 0) return false;


  DynamicJsonDocument doc(2560);
  DeserializationError err = deserializeJson(doc, payload);
  if (err) {
    Serial.print("[cripto] Error JSON: ");
    Serial.println(err.c_str());
    return false;
  }


  for (int i = CUR_BTC; i <= CUR_XNO; i++) {
    JsonObject obj = doc[monedas[i].idCoingecko];
    if (obj.isNull()) continue;
    precioActualUSD[i] = obj["usd"].as<float>();
    precioActualMXN[i] = obj["mxn"].as<float>();
    datosValidos[i] = true;
  }
  return true;
}


bool actualizarTipoCambio(int idx) {
  const char* base = (idx == CUR_USD) ? "USD" : "EUR";
  String url = String("https://api.frankfurter.dev/v1/latest?base=") + base + "&symbols=MXN";
  String payload = httpGet(url);
  if (payload.length() == 0) return false;


  DynamicJsonDocument doc(512);
  DeserializationError err = deserializeJson(doc, payload);
  if (err) {
    Serial.print("[fiat] Error JSON: ");
    Serial.println(err.c_str());
    return false;
  }


  if (doc["rates"]["MXN"].isNull()) {
    Serial.println("[fiat] Respuesta sin MXN.");
    return false;
  }


  precioActualMXN[idx] = doc["rates"]["MXN"].as<float>();
  datosValidos[idx] = true;
  return true;
}


bool actualizarGraficoCripto(int idx) {
  String url = String("https://api.coingecko.com/api/v3/coins/") +
               monedas[idx].idCoingecko + "/market_chart?vs_currency=usd&days=15";
  String payload = httpGet(url, 20000);
  if (payload.length() == 0) return false;


  DynamicJsonDocument doc(40000);
  DeserializationError err = deserializeJson(doc, payload);
  if (err) {
    Serial.print("[grafico-cripto] Error JSON: ");
    Serial.println(err.c_str());
    return false;
  }


  JsonArray prices = doc["prices"].as<JsonArray>();
  int total = prices.size();
  if (total < 2) return false;


  for (int i = 0; i < GRAPH_POINTS; i++) {
    int idxSrc = (int)((float)i / (GRAPH_POINTS - 1) * (total - 1));
    grafico[idx][i] = prices[idxSrc][1].as<float>();
  }
  precioHace15Dias[idx] = grafico[idx][0];
  graficoValido[idx] = true;
  return true;
}


bool actualizarGraficoFiat(int idx) {
  time_t ahora;
  time(&ahora);
  time_t hace15 = ahora - (15UL * 24UL * 60UL * 60UL);


  char fechaIni[11], fechaFin[11];
  formatearFecha(hace15, fechaIni, sizeof(fechaIni));
  formatearFecha(ahora,  fechaFin, sizeof(fechaFin));


  const char* base = (idx == CUR_USD) ? "USD" : "EUR";
  String url = String("https://api.frankfurter.dev/v1/") + fechaIni + ".." + fechaFin +
               "?base=" + base + "&symbols=MXN";
  String payload = httpGet(url);
  if (payload.length() == 0) return false;


  DynamicJsonDocument doc(4096);
  DeserializationError err = deserializeJson(doc, payload);
  if (err) {
    Serial.print("[grafico-fiat] Error JSON: ");
    Serial.println(err.c_str());
    return false;
  }


  JsonObject rates = doc["rates"];
  int total = rates.size();
  if (total < 2) return false;


  float temp[64];
  int n = 0;
  for (JsonPair kv : rates) {
    if (n >= 64) break;
    temp[n++] = kv.value()["MXN"].as<float>();
  }
  if (n < 2) return false;


  for (int i = 0; i < GRAPH_POINTS; i++) {
    int idxSrc = (int)((float)i / (GRAPH_POINTS - 1) * (n - 1));
    grafico[idx][i] = temp[idxSrc];
  }
  precioHace15Dias[idx] = grafico[idx][0];
  graficoValido[idx] = true;
  return true;
}


void actualizarTodo() {
  mostrarMensaje("Actualizando", "datos...");


  actualizarTipoCambio(CUR_USD);
  delay(600);
  actualizarTipoCambio(CUR_EUR);
  delay(600);
  actualizarPreciosCripto();
  delay(600);


  actualizarGraficoFiat(CUR_USD);
  delay(600);
  actualizarGraficoFiat(CUR_EUR);
  delay(600);
  actualizarGraficoCripto(CUR_BTC);
  delay(600);
  actualizarGraficoCripto(CUR_ETH);
  delay(600);
  actualizarGraficoCripto(CUR_TRX);
  delay(600);
  actualizarGraficoCripto(CUR_DOGE);
  delay(600);


  if (!actualizarGraficoCripto(CUR_XNO)) {
    Serial.println("[grafico-nano] Fallo, reintentando en 3s...");
    delay(3000);
    actualizarGraficoCripto(CUR_XNO);
  }


  lastFullUpdate = millis();
}


// ============================================================================
// FORMATEO DE NUMEROS
// ============================================================================
void insertarComas(long entero, char* out, size_t n) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%ld", entero);
  int len = strlen(buf);
  int ci = 0;
  for (int i = 0; i < len; i++) {
    out[ci++] = buf[i];
    int restante = len - i - 1;
    if (restante > 0 && restante % 3 == 0) out[ci++] = ',';
  }
  out[ci] = '\0';
}


void formatearNumero(float valor, char* buffer, size_t bufSize) {
  bool neg = valor < 0;
  if (neg) valor = -valor;


  long enteros = (long)valor;
  int decs = (int)((valor - enteros) * 100.0f + 0.5f);
  if (decs >= 100) { decs -= 100; enteros += 1; }


  char conComas[24];
  insertarComas(enteros, conComas, sizeof(conComas));
  snprintf(buffer, bufSize, "%s%s.%02d", neg ? "-" : "", conComas, decs);
}


void formatearCantidad(float valor, int decimales, char* buffer, size_t bufSize) {
  bool neg = valor < 0;
  float v = neg ? -valor : valor;


  long enteros = (long)v;
  char conComas[24];


  if (decimales <= 0) {
    insertarComas(enteros, conComas, sizeof(conComas));
    snprintf(buffer, bufSize, "%s%s", neg ? "-" : "", conComas);
    return;
  }


  double escala = pow(10, decimales);
  long decParte = (long)(((double)v - (double)enteros) * escala + 0.5);
  if (decParte >= (long)escala) {
    decParte -= (long)escala;
    enteros += 1;
  }


  insertarComas(enteros, conComas, sizeof(conComas));
  char decStr[16];
  snprintf(decStr, sizeof(decStr), "%0*ld", decimales, decParte);
  snprintf(buffer, bufSize, "%s%s.%s", neg ? "-" : "", conComas, decStr);
}


// Formatea un numero para que su punto decimal quede alineado con el de
// otras filas cuando el texto se dibuja con anclaje a la IZQUIERDA en una
// posicion X fija: la parte entera se rellena con espacios a la izquierda
// hasta completar "anchoEntero" caracteres (sin comas de miles, porque
// mezclar comas con este relleno no alinearia nada). Ejemplo con
// anchoEntero=3: "100.23" y "  5.12" tienen la misma longitud total, asi
// que sus puntos decimales caen en la misma columna de pantalla.
void formatearAlineado(float valor, int decimales, int anchoEntero, char* buffer, size_t bufSize) {
  bool neg = valor < 0;
  float v = neg ? -valor : valor;


  long enteros = (long)v;
  char decStr[16] = "";


  if (decimales > 0) {
    double escala = pow(10, decimales);
    long decParte = (long)(((double)v - (double)enteros) * escala + 0.5);
    if (decParte >= (long)escala) {
      decParte -= (long)escala;
      enteros += 1;
    }
    snprintf(decStr, sizeof(decStr), "%0*ld", decimales, decParte);
  }


  char enteroStr[16];
  snprintf(enteroStr, sizeof(enteroStr), "%s%ld", neg ? "-" : "", enteros);


  int relleno = anchoEntero - (int)strlen(enteroStr);
  if (relleno < 0) relleno = 0;


  int pos = 0;
  for (int i = 0; i < relleno && pos < (int)bufSize - 1; i++) buffer[pos++] = ' ';
  for (int i = 0; enteroStr[i] != '\0' && pos < (int)bufSize - 1; i++) buffer[pos++] = enteroStr[i];
  if (decimales > 0 && pos < (int)bufSize - 1) {
    buffer[pos++] = '.';
    for (int i = 0; decStr[i] != '\0' && pos < (int)bufSize - 1; i++) buffer[pos++] = decStr[i];
  }
  buffer[pos] = '\0';
}


void formatearPrecioMoneda(int idx, float valor, char* buffer, size_t bufSize) {
  bool neg = valor < 0;
  float v = neg ? -valor : valor;


  if (monedas[idx].esCripto && v > 10.0f) {
    long redondeado = (long)ceil(v);
    char conComas[24];
    insertarComas(redondeado, conComas, sizeof(conComas));
    snprintf(buffer, bufSize, "%s%s", neg ? "-" : "", conComas);
  } else {
    formatearNumero(neg ? -v : v, buffer, bufSize);
  }
}


// Simbolo de moneda para anteponer a un valor. Se probo "€" para EUR pero
// las fuentes numeradas de TFT_eSPI no tienen ese caracter (no renderiza
// en la pantalla real), asi que se usa "$" para todas las monedas.
const char* simboloMoneda(int idx) {
  return "$";
}


void obtenerPrecioParaMostrar(int idx, float* valor, bool* esMXN) {
  if (!monedas[idx].esCripto) {
    *valor = precioActualMXN[idx];
    *esMXN = true;
  } else {
    if (mostrarMXNenCripto) {
      *valor = precioActualMXN[idx];
      *esMXN = true;
    } else {
      *valor = precioActualUSD[idx];
      *esMXN = false;
    }
  }
}


// ============================================================================
// DIBUJO: insignia circular con el icono real de la moneda
// ============================================================================
void dibujarInsignia(int idx, int cx, int cy, int radio) {
  if (monedas[idx].icono != nullptr) {
    int x = cx - ICON_SIZE / 2;
    int y = cy - ICON_SIZE / 2;
    tft.pushImage(x, y, ICON_SIZE, ICON_SIZE, monedas[idx].icono);
    return;
  }
  tft.fillCircle(cx, cy, radio, monedas[idx].color);
  tft.drawCircle(cx, cy, radio, TFT_WHITE);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, monedas[idx].color);
  tft.setTextFont(2);
  tft.drawString(monedas[idx].simbolo, cx, cy);
}


void dibujarTextoAjustado(const char* texto, int cx, int cy, int anchoMax) {
  tft.setTextFont(4);
  if (tft.textWidth(texto) > anchoMax) {
    tft.setTextFont(2);
  }
  tft.setTextDatum(MC_DATUM);
  tft.drawString(texto, cx, cy);
}


// ============================================================================
// PANTALLA DE PRECIOS
// ============================================================================
void dibujarPantallaPrecio() {
  tft.fillScreen(TFT_BLACK);


  if (!datosValidos[monedaIndex]) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setTextFont(4);
    tft.drawString(monedas[monedaIndex].nombre, CX, CY - 15);
    tft.setTextFont(2);
    tft.drawString("Cargando...", CX, CY + 15);
    return;
  }


  float valor; bool esMXN;
  obtenerPrecioParaMostrar(monedaIndex, &valor, &esMXN);


  char numero[24];
  formatearPrecioMoneda(monedaIndex, valor, numero, sizeof(numero));
  char linea[26];
  snprintf(linea, sizeof(linea), "%s%s", simboloMoneda(monedaIndex), numero);


  dibujarInsignia(monedaIndex, CX, 62, 38);


  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  dibujarTextoAjustado(linea, CX, 135, 210);


  tft.setTextColor(monedas[monedaIndex].color, TFT_BLACK);
  tft.setTextFont(2);
  tft.setTextDatum(MC_DATUM);
  tft.drawString(esMXN ? "MXN" : "USD", CX, 172);
}


// ============================================================================
// PANTALLA DE GRAFICOS
// ============================================================================
void dibujarPantallaGrafico() {
  tft.fillScreen(TFT_BLACK);
  int idx = graficoIndex;


  if (!graficoValido[idx]) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setTextFont(4);
    tft.drawString(monedas[idx].nombre, CX, CY - 15);
    tft.setTextFont(2);
    tft.drawString("Cargando...", CX, CY + 15);
    return;
  }


  float actual = monedas[idx].esCripto ? precioActualUSD[idx] : grafico[idx][GRAPH_POINTS - 1];
  float hace15 = precioHace15Dias[idx];
  float pctCambio = ((actual - hace15) / hace15) * 100.0f;


  char buf[24], linea[24];


  dibujarInsignia(idx, CX, 40, 26);


  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  formatearPrecioMoneda(idx, actual, buf, sizeof(buf));
  dibujarTextoAjustado(buf, CX, 78, 200);


  tft.setTextFont(2);
  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  formatearPrecioMoneda(idx, hace15, buf, sizeof(buf));
  snprintf(linea, sizeof(linea), "Hace 15d: %s", buf);
  tft.drawString(linea, CX, 100);


  uint16_t colorPct = (pctCambio >= 0) ? TFT_GREEN : TFT_RED;
  tft.setTextColor(colorPct, TFT_BLACK);
  tft.setTextFont(4);
  snprintf(linea, sizeof(linea), "%s%.1f%%", (pctCambio >= 0 ? "+" : ""), pctCambio);
  tft.drawString(linea, CX, 128);


  const int GX = CX - 65, GY = 165, GW = 130, GH = 45;


  tft.drawLine(GX - 3, GY - 5, GX - 3, GY + GH + 3, TFT_DARKGREY);
  tft.drawLine(GX - 3, GY + GH + 3, GX + GW + 3, GY + GH + 3, TFT_DARKGREY);


  float minP = grafico[idx][0], maxP = grafico[idx][0];
  for (int i = 1; i < GRAPH_POINTS; i++) {
    if (grafico[idx][i] < minP) minP = grafico[idx][i];
    if (grafico[idx][i] > maxP) maxP = grafico[idx][i];
  }
  if (maxP == minP) maxP = minP + 1;


  float stepX = (float)GW / (GRAPH_POINTS - 1);
  int prevX = 0, prevY = 0;
  for (int i = 0; i < GRAPH_POINTS; i++) {
    int x = GX + (int)(i * stepX);
    int y = GY + GH - (int)(((grafico[idx][i] - minP) / (maxP - minP)) * GH);
    if (i > 0) {
      tft.drawLine(prevX, prevY, x, y, monedas[idx].color);
    }
    prevX = x;
    prevY = y;
  }
}


// ============================================================================
// PANTALLA DE MONTOS (portafolio)
// ============================================================================
void dibujarPantallaMonto() {
  tft.fillScreen(TFT_BLACK);
  int idx = montoIndex;


  if (!datosValidos[idx]) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setTextFont(4);
    tft.drawString(monedas[idx].nombre, CX, CY - 15);


    tft.setTextFont(2);
    tft.drawString("Cargando...", CX, CY + 15);
    return;
  }


  // Valor total de las unidades de la moneda convertido a pesos mexicanos
  float valorMXN = tenencias[idx] * precioActualMXN[idx];


  // Cantidad de monedas que posee el usuario
  char cantidadStr[24];
  formatearCantidad(
    tenencias[idx],
    decimalesTenencia[idx],
    cantidadStr,
    sizeof(cantidadStr)
  );


  // Valor de la cartera en MXN
  char valorStr[24];
  formatearNumero(
    valorMXN,
    valorStr,
    sizeof(valorStr)
  );


  // Se añade explícitamente la unidad MXN
  char linea3[36];
  snprintf(
    linea3,
    sizeof(linea3),
    "%s%s MXN",
    simboloMoneda(idx),
    valorStr
  );


  // Icono de la moneda
  dibujarInsignia(idx, CX, 55, 34);


  // Cantidad de monedas
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  dibujarTextoAjustado(
    cantidadStr,
    CX,
    118,
    210
  );


  // Valor equivalente en pesos mexicanos
  tft.setTextColor(monedas[idx].color, TFT_BLACK);
  dibujarTextoAjustado(
    linea3,
    CX,
    155,
    210
  );
}


// ============================================================================
// VENTANA "LISTA": todas las monedas de un vistazo
// SELECT cicla 4 pantallas: Cantidad -> Precio (USD) -> Precio (MXN) -> Total
// ============================================================================
// Las monedas agregadas por el usuario se muestran despues de las 7 fijas,
// separadas por una linea. Estas funciones tratan ambos grupos como una
// sola secuencia indexada 0..totalMonedasTodas()-1 para no duplicar la
// logica de dibujo en cada pantalla.
int totalMonedasTodas() {
  return NUM_MONEDAS + totalMonedasExtra;
}

const char* tickerPara(int i) {
  return (i < NUM_MONEDAS) ? monedas[i].nombre : monedasExtra[i - NUM_MONEDAS].ticker;
}

uint16_t colorPara(int i) {
  return (i < NUM_MONEDAS) ? monedas[i].color : TFT_LIGHTGREY;
}

bool datosValidosPara(int i) {
  return (i < NUM_MONEDAS) ? datosValidos[i] : monedasExtra[i - NUM_MONEDAS].datosValidos;
}

float precioParaMostrar(int i, bool mxn) {
  if (i < NUM_MONEDAS) {
    return monedas[i].esCripto ? (mxn ? precioActualMXN[i] : precioActualUSD[i]) : precioActualMXN[i];
  }
  MonedaExtra &m = monedasExtra[i - NUM_MONEDAS];
  float tasa = mxn ? m.precioMXN : m.precioUSD;
  // Fiat extra: mostrar el valor de lo que se tiene (monto x tasa), no la
  // tasa desnuda -- a diferencia de una cripto, a un usuario le interesa
  // "cuanto valen mis libras" mas que "cual es el tipo de cambio".
  return m.esCripto ? tasa : (m.tenencia * tasa);
}

float montoMXNPara(int i) {
  if (i < NUM_MONEDAS) return tenencias[i] * precioActualMXN[i];
  MonedaExtra &m = monedasExtra[i - NUM_MONEDAS];
  return m.tenencia * m.precioMXN;
}


// El "virtual row" del scroll ahora coincide 1:1 con el indice combinado
// de moneda (hardcoded + extra) -- el salto de linea entre ambos grupos
// ya NO cuenta como una fila mas, es solo un espacio chico al dibujar.
// Esto evita que el espaciador le "robe" un cupo a la ventana visible,
// que era lo que dejaba la primera moneda agregada fuera de vista hasta
// desplazarse.
int totalFilasVirtualesLista() {
  return totalMonedasTodas();
}

// Fila virtual que deberia quedar visible: la moneda resaltada, o la
// primera fila (0) si no hay ninguna seleccionada -- asi, apenas se
// entra a la pantalla o se deja de navegar la seleccion, el scroll vuelve
// a mostrar las monedas fijas desde arriba.
int filaVirtualObjetivo() {
  return (monedaSeleccionada >= 0) ? monedaSeleccionada : 0;
}

void ajustarScrollLista(int visibles) {
  int totalVirtual = totalFilasVirtualesLista();
  int objetivo = filaVirtualObjetivo();


  if (objetivo < listaScrollFila) listaScrollFila = objetivo;
  if (objetivo >= listaScrollFila + visibles) listaScrollFila = objetivo - visibles + 1;
  if (listaScrollFila < 0) listaScrollFila = 0;


  int maxScroll = totalVirtual - visibles;
  if (maxScroll < 0) maxScroll = 0;
  if (listaScrollFila > maxScroll) listaScrollFila = maxScroll;
}


// Fila de dos columnas usada por las 4 sub-pantallas: el ticker de la
// moneda queda alineado en una columna a la izquierda, y el valor
// centrado en su propia columna (no pegado al ticker), para que los
// numeros de todas las filas queden alineados entre si.
void dibujarFilaListaDosColumnas(int y, const char* ticker, const char* valor, uint16_t color, bool seleccionada = false) {
  const int X_TICKER = 85; // borde derecho de la columna del ticker
  const int X_VALOR = 95;  // borde izquierdo de la columna del valor
  const int FILA_H_HIGHLIGHT = 18;


  if (seleccionada) {
    tft.fillRoundRect(50, y - FILA_H_HIGHLIGHT / 2, 140, FILA_H_HIGHLIGHT, 6, TFT_DARKGREY);
  }


  tft.setTextColor(color, seleccionada ? TFT_DARKGREY : TFT_BLACK);
  tft.setTextFont(2);


  tft.setTextDatum(MR_DATUM);
  tft.drawString(ticker, X_TICKER, y);


  tft.setTextDatum(ML_DATUM);
  tft.drawString(valor, X_VALOR, y);
}


// Pantalla 1: cantidad que se tiene de cada moneda (tal cual se captura
// en el modo de edicion), sin convertir a ningun valor monetario
void dibujarPantallaListaCantidad() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.setTextFont(2);
  tft.drawString("Cantidad", CX, 14);


  const int Y0 = 30;
  const int FILA_H = 20;
  const int VISIBLES = 8;
  const int GAP_LINEA = 10; // salto de linea entre fijas y extra, no una fila entera


  ajustarScrollLista(VISIBLES);


  int y = Y0;
  for (int fila = 0; fila < VISIBLES; fila++) {
    int v = listaScrollFila + fila;
    if (v >= totalFilasVirtualesLista()) break;


    if (v == NUM_MONEDAS && totalMonedasExtra > 0) {
      y += GAP_LINEA;
    }


    int i = v;
    char numero[24];
    char valor[24];
    bool seleccionada = (i == monedaSeleccionada);


    if (i < NUM_MONEDAS) {
      int decimales = decimalesTenencia[i];
      if (i == CUR_TRX || i == CUR_DOGE) decimales = 8; // solo en esta pantalla
      formatearAlineado(tenencias[i], decimales, 3, numero, sizeof(numero));
      if (i == CUR_USD || i == CUR_EUR) {
        snprintf(valor, sizeof(valor), "%s%s", simboloMoneda(i), numero);
      } else {
        snprintf(valor, sizeof(valor), "%s", numero); // criptos: solo la cantidad, sin simbolo
      }
    } else {
      // monedas extra: fiat se muestra como USD/EUR (con $, 2 decimales);
      // cripto se muestra sin simbolo, con 8 decimales
      MonedaExtra &m = monedasExtra[i - NUM_MONEDAS];
      if (m.esCripto) {
        formatearAlineado(m.tenencia, 8, 3, numero, sizeof(numero));
        snprintf(valor, sizeof(valor), "%s", numero);
      } else {
        formatearAlineado(m.tenencia, 2, 3, numero, sizeof(numero));
        snprintf(valor, sizeof(valor), "$%s", numero);
      }
    }


    dibujarFilaListaDosColumnas(y, tickerPara(i), valor, colorPara(i), seleccionada);
    y += FILA_H;
  }


  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.setTextFont(1);


  if (monedaSeleccionada < 0) {
    tft.drawString("Manten SELECT: agregar", CX, 216);
  } else {
    if (monedaSeleccionada >= NUM_MONEDAS) {
      tft.drawString("Doble SELECT: borrar", CX, 204);
    }
    tft.drawString("Manten SELECT: editar", CX, 216);
  }
}


// Pantallas 2 y 3: precio de cada moneda, en USD o en MXN segun el
// parametro (fiat solo tiene sentido en MXN, siempre se muestra asi)
void dibujarPantallaListaPrecio(bool mxn) {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.setTextFont(2);
  tft.drawString(mxn ? "Precios (MXN)" : "Precios (USD)", CX, 14);


  int totalFilas = totalMonedasTodas();


  // Primera pasada: formatear cada precio con comas de miles y 2
  // decimales, y encontrar el ancho maximo entre todas las filas.
  char numeros[NUM_MONEDAS + MAX_MONEDAS_EXTRA][24];
  int anchoMax = 0;


  for (int i = 0; i < totalFilas; i++) {
    if (!datosValidosPara(i)) {
      snprintf(numeros[i], sizeof(numeros[i]), "--");
    } else {
      formatearNumero(precioParaMostrar(i, mxn), numeros[i], sizeof(numeros[i]));
    }
    int len = (int)strlen(numeros[i]);
    if (len > anchoMax) anchoMax = len;
  }


  const int Y0 = 30;
  const int FILA_H = 20;
  const int VISIBLES = 8;
  const int GAP_LINEA = 10; // salto de linea entre fijas y extra, no una fila entera


  ajustarScrollLista(VISIBLES);


  // Segunda pasada: rellenar con espacios a la izquierda hasta el ancho
  // maximo, para que el punto decimal quede en la misma columna en
  // todas las filas.
  int y = Y0;
  for (int fila = 0; fila < VISIBLES; fila++) {
    int v = listaScrollFila + fila;
    if (v >= totalFilasVirtualesLista()) break;


    if (v == NUM_MONEDAS && totalMonedasExtra > 0) {
      y += GAP_LINEA;
    }


    int i = v;


    char valor[32];
    int relleno = anchoMax - (int)strlen(numeros[i]);
    if (relleno < 0) relleno = 0;


    int pos = 0;
    const char* simbolo = simboloMoneda(i);
    for (int s = 0; simbolo[s] != '\0'; s++) valor[pos++] = simbolo[s];
    for (int r = 0; r < relleno; r++) valor[pos++] = ' ';
    for (int c = 0; numeros[i][c] != '\0'; c++) valor[pos++] = numeros[i][c];
    valor[pos] = '\0';


    bool seleccionada = (i == monedaSeleccionada);
    dibujarFilaListaDosColumnas(y, tickerPara(i), valor, colorPara(i), seleccionada);
    y += FILA_H;
  }
}


// Pantalla 4: Total del portafolio + monto en MXN de cada moneda
void dibujarPantallaListaMontos() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  int totalFilas = totalMonedasTodas();


  bool todoValido = true;
  for (int i = 0; i < totalFilas; i++) {
    if (!datosValidosPara(i)) { todoValido = false; break; }
  }


  double totalMXN = 0;
  if (todoValido) {
    for (int i = 0; i < totalFilas; i++) {
      totalMXN += (double)montoMXNPara(i);
    }
  }


  char lineaTotal[32];
  if (todoValido) {
    long redondeado = (long)(totalMXN + 0.5);
    char conComas[24];
    insertarComas(redondeado, conComas, sizeof(conComas));
    snprintf(lineaTotal, sizeof(lineaTotal), "Total  $%s", conComas);
  } else {
    snprintf(lineaTotal, sizeof(lineaTotal), "Total  --");
  }
  tft.setTextColor(TFT_GOLD, TFT_BLACK);
  tft.setTextFont(2);
  tft.drawString(lineaTotal, CX, 18);


  // Primera pasada: formatear con comas de miles y 2 decimales, y
  // encontrar el ancho maximo entre todas las filas.
  char numeros[NUM_MONEDAS + MAX_MONEDAS_EXTRA][24];
  int anchoMax = 0;


  for (int i = 0; i < totalFilas; i++) {
    if (!datosValidosPara(i)) {
      snprintf(numeros[i], sizeof(numeros[i]), "--");
    } else {
      formatearNumero(montoMXNPara(i), numeros[i], sizeof(numeros[i]));
    }
    int len = (int)strlen(numeros[i]);
    if (len > anchoMax) anchoMax = len;
  }


  const int Y0 = 42;
  const int FILA_H = 20;
  const int VISIBLES = 8;
  const int GAP_LINEA = 10; // salto de linea entre fijas y extra, no una fila entera


  ajustarScrollLista(VISIBLES);


  // Segunda pasada: rellenar con espacios a la izquierda hasta el ancho
  // maximo, para que el punto decimal quede alineado en todas las filas.
  int y = Y0;
  for (int fila = 0; fila < VISIBLES; fila++) {
    int v = listaScrollFila + fila;
    if (v >= totalFilasVirtualesLista()) break;


    if (v == NUM_MONEDAS && totalMonedasExtra > 0) {
      y += GAP_LINEA;
    }


    int i = v;


    char valor[32];
    int relleno = anchoMax - (int)strlen(numeros[i]);
    if (relleno < 0) relleno = 0;


    int pos = 0;
    const char* simbolo = simboloMoneda(i);
    for (int s = 0; simbolo[s] != '\0'; s++) valor[pos++] = simbolo[s];
    for (int r = 0; r < relleno; r++) valor[pos++] = ' ';
    for (int c = 0; numeros[i][c] != '\0'; c++) valor[pos++] = numeros[i][c];
    valor[pos] = '\0';


    bool seleccionada = (i == monedaSeleccionada);
    dibujarFilaListaDosColumnas(y, tickerPara(i), valor, colorPara(i), seleccionada);
    y += FILA_H;
  }
}


void dibujarPantallaLista() {
  if (listaEstado == 0) dibujarPantallaListaCantidad();
  else if (listaEstado == 1) dibujarPantallaListaPrecio(false);
  else if (listaEstado == 2) dibujarPantallaListaPrecio(true);
  else dibujarPantallaListaMontos();
}


// ============================================================================
// PANTALLA "AGREGAR MONEDA": teclado de letras + busqueda en CoinGecko
// ============================================================================
void entrarModoAgregarMoneda() {
  nuevaMonedaBuffer[0] = '\0';
  nuevaMonedaLen = 0;
  agCursorFila = 0;
  agCursorCol = 0;
  modoActual = MODO_AGREGAR_MONEDA;
  dibujarPantallaActual();
}


void dibujarPantallaAgregarMoneda() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(2);
  tft.drawString("Agregar moneda", CX, 14);


  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  tft.setTextFont(4);
  tft.drawString(nuevaMonedaLen ? nuevaMonedaBuffer : "_", CX, 34);


  const int CELL_W = 30;
  const int CELL_H = 26;
  const int Y0 = 56;
  const int ANCHO_TOTAL = TECLADO_AGREGAR_COLUMNAS * CELL_W;
  const int X_INICIO = CX - ANCHO_TOTAL / 2; // igual para todas las filas


  for (int fila = 0; fila < TECLADO_AGREGAR_FILAS; fila++) {
    int y = Y0 + fila * (CELL_H + 2);


    for (int col = 0; col < TECLADO_AGREGAR_COLUMNAS; col++) {
      char c = TECLADO_AGREGAR[fila][col];
      if (c == ' ') continue; // celda vacia, no se dibuja ni se puede seleccionar


      int x = X_INICIO + col * CELL_W;
      bool resaltada = (fila == agCursorFila && col == agCursorCol);


      if (resaltada) tft.fillRoundRect(x + 1, y + 1, CELL_W - 2, CELL_H - 2, 4, TFT_DARKGREY);
      tft.drawRoundRect(x, y, CELL_W, CELL_H, 4, TFT_LIGHTGREY);


      int cx = x + CELL_W / 2;
      int cy = y + CELL_H / 2;
      tft.setTextColor(TFT_WHITE, resaltada ? TFT_DARKGREY : TFT_BLACK);


      if (c == '\x03') {
        tft.setTextFont(1);
        tft.drawString("<-", cx, cy);
      } else if (c == '\x04') {
        dibujarIconoAceptar(cx, cy, TFT_GREEN);
      } else if (c == '\x05') {
        dibujarIconoCancelar(cx, cy, TFT_RED);
      } else {
        char txt[2] = { c, '\0' };
        tft.setTextFont(2);
        tft.drawString(txt, cx, cy);
      }
    }
  }
}


// Busca, dentro de una fila, la columna con contenido mas cercana a
// "colObjetivo" (expandiendo simetricamente hacia ambos lados). Se usa
// al moverse Arriba/Abajo: se intenta mantener la MISMA columna absoluta,
// y si esa columna esta vacia en la fila destino, se cae en la celda con
// contenido mas cercana en lugar de seguir buscando fila tras fila.
int columnaMasCercanaConContenido(int fila, int colObjetivo) {
  if (TECLADO_AGREGAR[fila][colObjetivo] != ' ') return colObjetivo;
  for (int d = 1; d < TECLADO_AGREGAR_COLUMNAS; d++) {
    int izq = colObjetivo - d;
    int der = colObjetivo + d;
    if (izq >= 0 && TECLADO_AGREGAR[fila][izq] != ' ') return izq;
    if (der < TECLADO_AGREGAR_COLUMNAS && TECLADO_AGREGAR[fila][der] != ' ') return der;
  }
  return colObjetivo;
}


void moverCursorAgregar(int dFila, int dCol) {
  if (dFila != 0) {
    // Vertical: cambia de fila conservando la columna absoluta; si esa
    // columna esta vacia en la fila destino, salta a la mas cercana con
    // contenido (no sigue buscando en otras filas).
    agCursorFila = (agCursorFila + dFila + TECLADO_AGREGAR_FILAS) % TECLADO_AGREGAR_FILAS;
    agCursorCol = columnaMasCercanaConContenido(agCursorFila, agCursorCol);
  } else {
    // Horizontal: se mueve en la misma fila, saltando celdas vacias en
    // la direccion del movimiento.
    int intentos = 0;
    do {
      agCursorCol = (agCursorCol + dCol + TECLADO_AGREGAR_COLUMNAS) % TECLADO_AGREGAR_COLUMNAS;
      intentos++;
    } while (TECLADO_AGREGAR[agCursorFila][agCursorCol] == ' ' && intentos < TECLADO_AGREGAR_COLUMNAS);
  }
  dibujarPantallaActual();
}


void entrarModoAgregarMonto();  // adelanto, definida mas abajo


// Busca en CoinGecko la moneda escrita. Si existe, guarda sus datos en
// "monedaPendiente" (aun sin confirmar) y pasa a la pantalla de monto.
// Si no existe, avisa y regresa al teclado de letras para reintentar.
void intentarAgregarMoneda() {
  if (nuevaMonedaLen == 0) return;


  // Verificar duplicados antes de gastar una llamada de red: las 7 fijas,
  // MXN, o cualquier moneda extra ya agregada.
  if (monedaYaExiste(nuevaMonedaBuffer)) {
    mostrarMensaje("Moneda", "duplicada");
    delay(2000);
    nuevaMonedaBuffer[0] = '\0';
    nuevaMonedaLen = 0;
    agCursorFila = 0;
    agCursorCol = 0;
    modoActual = MODO_AGREGAR_MONEDA;
    dibujarPantallaActual();
    return;
  }


  mostrarMensaje("Buscando...", nuevaMonedaBuffer);


  bool encontrada = false;


  // Etapa 1: ¿es un codigo de moneda fiat que la API de tipo de cambio
  // soporta? (ej. GBP, AUD, JPY...)
  if (esCodigoFiatSoportado(nuevaMonedaBuffer)) {
    String url = String("https://api.frankfurter.dev/v1/latest?base=") +
                 nuevaMonedaBuffer + "&symbols=MXN,USD";
    String payload = httpGet(url);


    if (payload.length() > 0) {
      DynamicJsonDocument doc(512);
      if (!deserializeJson(doc, payload) && !doc["rates"]["MXN"].isNull() && !doc["rates"]["USD"].isNull()) {
        strncpy(monedaPendiente.ticker, nuevaMonedaBuffer, sizeof(monedaPendiente.ticker) - 1);
        monedaPendiente.ticker[sizeof(monedaPendiente.ticker) - 1] = '\0';
        monedaPendiente.idCoingecko[0] = '\0'; // no aplica para fiat


        // Tasas de cambio reales (no se duplica MXN en USD como antes)
        monedaPendiente.precioMXN = doc["rates"]["MXN"].as<float>();
        monedaPendiente.precioUSD = doc["rates"]["USD"].as<float>();


        monedaPendiente.tenencia = 0;
        monedaPendiente.datosValidos = true;
        monedaPendiente.esCripto = false;


        encontrada = true;
      }
    }
  }


  // Etapa 2: si no es una moneda fiat reconocida, buscarla como
  // criptomoneda en CoinGecko.
  if (!encontrada) {
    String url = String("https://api.coingecko.com/api/v3/search?query=") + nuevaMonedaBuffer;
    String payload = httpGet(url);


    if (payload.length() > 0) {
      DynamicJsonDocument doc(4096);
      if (!deserializeJson(doc, payload)) {
        JsonArray coins = doc["coins"].as<JsonArray>();


        // CoinGecko's search es una busqueda difusa: el primer resultado
        // no siempre es una coincidencia real (ej. "CHL" puede devolver
        // un token sin relacion en vez de "no encontrado"). Por eso se
        // exige que el symbol coincida EXACTO con lo que se escribio,
        // en vez de aceptar a ciegas el primer resultado.
        for (int c = 0; c < coins.size(); c++) {
          JsonObject candidato = coins[c];
          const char* symbolCand = candidato["symbol"] | "";
          String simboloUpper = String(symbolCand);
          simboloUpper.toUpperCase();


          if (simboloUpper == nuevaMonedaBuffer) {
            const char* id = candidato["id"] | "";
            if (strlen(id) > 0) {
              strncpy(monedaPendiente.idCoingecko, id, sizeof(monedaPendiente.idCoingecko) - 1);
              monedaPendiente.idCoingecko[sizeof(monedaPendiente.idCoingecko) - 1] = '\0';


              strncpy(monedaPendiente.ticker, simboloUpper.c_str(), sizeof(monedaPendiente.ticker) - 1);
              monedaPendiente.ticker[sizeof(monedaPendiente.ticker) - 1] = '\0';


              monedaPendiente.tenencia = 0;
              monedaPendiente.datosValidos = false;
              monedaPendiente.esCripto = true;


              encontrada = true;
              break;
            }
          }
        }
      }
    }
  }


  if (!encontrada) {
    mostrarMensaje("Moneda no", "encontrada");
    delay(2000);
    nuevaMonedaBuffer[0] = '\0';
    nuevaMonedaLen = 0;
    agCursorFila = 0;
    agCursorCol = 0;
    modoActual = MODO_AGREGAR_MONEDA;
    dibujarPantallaActual();
    return;
  }


  // Si fue cripto, intentar traer el precio de una vez, para no mostrar
  // "--" innecesariamente (las fiat ya quedaron resueltas en la etapa 1).
  if (monedaPendiente.esCripto) {
    String urlPrecio = String("https://api.coingecko.com/api/v3/simple/price?ids=") +
                        monedaPendiente.idCoingecko + "&vs_currencies=usd,mxn";
    String payloadPrecio = httpGet(urlPrecio);
    if (payloadPrecio.length() > 0) {
      DynamicJsonDocument docPrecio(512);
      if (!deserializeJson(docPrecio, payloadPrecio)) {
        JsonObject obj = docPrecio[monedaPendiente.idCoingecko];
        if (!obj.isNull()) {
          monedaPendiente.precioUSD = obj["usd"] | 0.0f;
          monedaPendiente.precioMXN = obj["mxn"] | 0.0f;
          monedaPendiente.datosValidos = true;
        }
      }
    }
  }


  entrarModoAgregarMonto();
}


void confirmarTeclaAgregar() {
  char c = TECLADO_AGREGAR[agCursorFila][agCursorCol];


  if (c == '\x03') {
    if (nuevaMonedaLen > 0) {
      nuevaMonedaBuffer[--nuevaMonedaLen] = '\0';
      dibujarPantallaActual();
    }
    return;
  }
  if (c == '\x04') {
    intentarAgregarMoneda();
    return;
  }
  if (c == '\x05') {
    modoActual = MODO_LISTA;
    listaEstado = 0;
    monedaSeleccionada = -1;
    listaScrollFila = 0;
    dibujarPantallaActual();
    return;
  }


  if (nuevaMonedaLen < (int)sizeof(nuevaMonedaBuffer) - 1) {
    nuevaMonedaBuffer[nuevaMonedaLen++] = c;
    nuevaMonedaBuffer[nuevaMonedaLen] = '\0';
    dibujarPantallaActual();
  }
}


// ============================================================================
// PANTALLA DE MONTO PARA LA MONEDA NUEVA
// ============================================================================
void entrarModoAgregarMonto() {
  modoEdicionActiva = false;
  indiceEnEdicion = -1;
  nuevoMontoBuffer[0] = '\0';
  nuevoMontoLen = 0;
  nmCursorFila = 0;
  nmCursorCol = 0;
  modoActual = MODO_AGREGAR_MONEDA_MONTO;
  dibujarPantallaActual();
}


// Formatea un valor float como texto plano editable (sin comas ni
// simbolos), recortando ceros sobrantes -- ej. 78.0 -> "78",
// 0.50000000 -> "0.5". Se usa para precargar el buffer al editar.
void formatearParaEditar(float valor, char* out, size_t outSize) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%.8f", valor);
  int len = (int)strlen(buf);
  while (len > 0 && buf[len - 1] == '0') buf[--len] = '\0';
  if (len > 0 && buf[len - 1] == '.') buf[--len] = '\0';
  strncpy(out, buf, outSize - 1);
  out[outSize - 1] = '\0';
}


// Entra a la MISMA pantalla de monto, pero para editar una moneda que ya
// existe (fija o extra) en vez de agregar una nueva. idx es el indice
// combinado (0..NUM_MONEDAS-1 = fija, NUM_MONEDAS.. = extra).
void entrarModoEditarMonto(int idx) {
  modoEdicionActiva = true;
  indiceEnEdicion = idx;


  float valorActual = (idx < NUM_MONEDAS) ? tenencias[idx] : monedasExtra[idx - NUM_MONEDAS].tenencia;
  formatearParaEditar(valorActual, nuevoMontoBuffer, sizeof(nuevoMontoBuffer));
  nuevoMontoLen = (int)strlen(nuevoMontoBuffer);


  nmCursorFila = 0;
  nmCursorCol = 0;
  modoActual = MODO_AGREGAR_MONEDA_MONTO;
  dibujarPantallaActual();
}


void dibujarPantallaAgregarMonto() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  tft.setTextFont(2);
  const char* tickerMostrar = modoEdicionActiva ? tickerPara(indiceEnEdicion) : monedaPendiente.ticker;
  tft.drawString(tickerMostrar, CX, 16);


  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(4);
  const char* mostrar = (nuevoMontoLen == 0) ? "0" : nuevoMontoBuffer;
  tft.drawString(mostrar, CX, 40);


  const int CELL_W = 46;
  const int CELL_H = 34;
  const int Y0 = 68;
  const int X0 = CX - (4 * CELL_W) / 2;


  for (int f = 0; f < 4; f++) {
    for (int c = 0; c < 4; c++) {
      char tecla = TECLADO_MONTO_NUEVO[f][c];
      if (tecla == ' ') continue;


      int x0 = X0 + c * CELL_W;
      int y0 = Y0 + f * CELL_H;
      bool resaltada = (f == nmCursorFila && c == nmCursorCol);


      if (resaltada) tft.fillRect(x0 + 1, y0 + 1, CELL_W - 2, CELL_H - 2, TFT_DARKGREY);
      tft.drawRect(x0, y0, CELL_W, CELL_H, TFT_LIGHTGREY);


      int cx = x0 + CELL_W / 2;
      int cy = y0 + CELL_H / 2;
      tft.setTextColor(TFT_WHITE, resaltada ? TFT_DARKGREY : TFT_BLACK);


      if (tecla == '\x03') {
        tft.setTextFont(1);
        tft.drawString("<-", cx, cy);
      } else if (tecla == '\x04') {
        dibujarIconoAceptar(cx, cy, TFT_GREEN);
      } else if (tecla == '\x05') {
        dibujarIconoCancelar(cx, cy, TFT_RED);
      } else {
        char txt[2] = { tecla, '\0' };
        tft.setTextFont(4);
        tft.drawString(txt, cx, cy);
      }
    }
  }
}


void moverCursorAgregarMonto(int dFila, int dCol) {
  for (int intento = 0; intento < 16; intento++) {
    nmCursorFila = (nmCursorFila + dFila + 4) % 4;
    nmCursorCol = (nmCursorCol + dCol + 4) % 4;
    if (TECLADO_MONTO_NUEVO[nmCursorFila][nmCursorCol] != ' ') break;
  }
  dibujarPantallaActual();
}


void confirmarTeclaAgregarMonto() {
  char tecla = TECLADO_MONTO_NUEVO[nmCursorFila][nmCursorCol];


  if (tecla == ' ') return;


  if (tecla == '\x03') { // borrar el ultimo digito
    if (nuevoMontoLen > 0) {
      nuevoMontoBuffer[--nuevoMontoLen] = '\0';
      dibujarPantallaActual();
    }
    return;
  }


  if (tecla == '\x04') { // aceptar: guardar el monto
    float nuevoValor = (nuevoMontoLen > 0) ? atof(nuevoMontoBuffer) : 0.0f;


    if (modoEdicionActiva) {
      // Editando una moneda existente: actualizar en el lugar.
      if (indiceEnEdicion < NUM_MONEDAS) {
        guardarTenencia(indiceEnEdicion, nuevoValor); // ya persiste en NVS
      } else {
        monedasExtra[indiceEnEdicion - NUM_MONEDAS].tenencia = nuevoValor;
        guardarMonedasExtraEnNVS();
      }
    } else {
      // Agregando una moneda nueva: confirmar la pendiente.
      if (totalMonedasExtra < MAX_MONEDAS_EXTRA) {
        monedaPendiente.tenencia = nuevoValor;
        monedasExtra[totalMonedasExtra] = monedaPendiente;
        totalMonedasExtra++;
        reordenarMonedasExtra();
        guardarMonedasExtraEnNVS();
      }
    }


    modoEdicionActiva = false;
    indiceEnEdicion = -1;
    modoActual = MODO_LISTA;
    listaEstado = 0;
    monedaSeleccionada = -1;
    listaScrollFila = 0;
    dibujarPantallaActual();
    return;
  }


  if (tecla == '\x05') { // cancelar: descarta cambios (agregar o editar)
    modoEdicionActiva = false;
    indiceEnEdicion = -1;
    modoActual = MODO_LISTA;
    listaEstado = 0;
    monedaSeleccionada = -1;
    listaScrollFila = 0;
    dibujarPantallaActual();
    return;
  }


  if (tecla == '.') {
    bool yaTienePunto = false;
    for (int i = 0; i < nuevoMontoLen; i++) if (nuevoMontoBuffer[i] == '.') yaTienePunto = true;
    if (yaTienePunto) return;
  }


  if (nuevoMontoLen < (int)sizeof(nuevoMontoBuffer) - 1) {
    nuevoMontoBuffer[nuevoMontoLen++] = tecla;
    nuevoMontoBuffer[nuevoMontoLen] = '\0';
    dibujarPantallaActual();
  }
}


// ============================================================================
// ICONOS COMPARTIDOS (usados en varias pantallas: agregar/editar/borrar
// monedas, borrar redes WiFi, etc.)
// ============================================================================
// Check verde (aceptar): dos trazos formando una palomita
void dibujarIconoAceptar(int cx, int cy, uint16_t color) {
  for (int g = -1; g <= 1; g++) { // grosor extra
    tft.drawLine(cx - 9, cy + g, cx - 2, cy + 7 + g, color);
    tft.drawLine(cx - 2, cy + 7 + g, cx + 10, cy - 8 + g, color);
  }
}


// X roja (cancelar): dos lineas cruzadas
void dibujarIconoCancelar(int cx, int cy, uint16_t color) {
  for (int g = -1; g <= 1; g++) {
    tft.drawLine(cx - 9, cy - 9 + g, cx + 9, cy + 9 + g, color);
    tft.drawLine(cx - 9, cy + 9 + g, cx + 9, cy - 9 + g, color);
  }
}


// ============================================================================
// PANTALLA DE AJUSTES (Configuracion)
// ============================================================================
// Pantalla "landing": solo el icono de engranaje y el texto "Config". Es la
// parada del carrusel; SELECT entra al menu real de configuracion.
void dibujarPantallaAjustes() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  int xIcono = CX - ICON_SIZE / 2;
  int yIcono = 55 - ICON_SIZE / 2;
  tft.pushImage(xIcono, yIcono, ICON_SIZE, ICON_SIZE, gear_icon);


  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(4);
  tft.drawString("Config", CX, 150);
}


// Menu real de configuracion: Red WiFi, Memoria, y el boton de salida (✔).
// Se entra a esta pantalla presionando SELECT en la pantalla anterior.
void dibujarPantallaAjustesMenu() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  bool wifiSel = (ajustesFila == 0);
  bool memoriaSel = (ajustesFila == 1);


  if (wifiSel) {
    tft.fillRoundRect(30, 45, 180, 40, 8, TFT_DARKGREY);
  }
  tft.setTextColor(TFT_WHITE, wifiSel ? TFT_DARKGREY : TFT_BLACK);
  tft.setTextFont(4);
  tft.drawString("Red WiFi", CX, 65);


  if (memoriaSel) {
    tft.fillRoundRect(30, 95, 180, 40, 8, TFT_DARKGREY);
  }
  tft.setTextColor(TFT_WHITE, memoriaSel ? TFT_DARKGREY : TFT_BLACK);
  tft.setTextFont(4);
  tft.drawString("Memoria", CX, 115);
}


// ============================================================================
// PERSISTENCIA DE REDES WIFI GUARDADAS (NVS via Preferences)
// ============================================================================
void cargarRedesGuardadas() {
  prefsRedes.begin("wifiredes", false);
  totalRedesGuardadas = prefsRedes.getInt("total", 0);
  if (totalRedesGuardadas > MAX_REDES_GUARDADAS) totalRedesGuardadas = MAX_REDES_GUARDADAS;
  for (int i = 0; i < totalRedesGuardadas; i++) {
    String claveSsid = "ssid" + String(i);
    String clavePass = "pass" + String(i);
    redesGuardadas[i].ssid = prefsRedes.getString(claveSsid.c_str(), "");
    redesGuardadas[i].password = prefsRedes.getString(clavePass.c_str(), "");
  }
}


void guardarRedesGuardadasEnNVS() {
  prefsRedes.putInt("total", totalRedesGuardadas);
  for (int i = 0; i < totalRedesGuardadas; i++) {
    String claveSsid = "ssid" + String(i);
    String clavePass = "pass" + String(i);
    prefsRedes.putString(claveSsid.c_str(), redesGuardadas[i].ssid);
    prefsRedes.putString(clavePass.c_str(), redesGuardadas[i].password);
  }
}


// Igual que las redes guardadas: solo se persiste lo que el usuario
// realmente escribio (ticker, id de CoinGecko si aplica, cantidad, y si
// es fiat o cripto). Los precios se vuelven a consultar al arrancar, no
// tiene sentido guardar datos de mercado que ya estaran viejos.
void cargarMonedasExtraGuardadas() {
  prefsMonedas.begin("monedasx", false);
  totalMonedasExtra = prefsMonedas.getInt("total", 0);
  if (totalMonedasExtra > MAX_MONEDAS_EXTRA) totalMonedasExtra = MAX_MONEDAS_EXTRA;
  for (int i = 0; i < totalMonedasExtra; i++) {
    String claveTicker = "tkr" + String(i);
    String claveId = "id" + String(i);
    String claveTen = "ten" + String(i);
    String claveCripto = "cri" + String(i);


    String ticker = prefsMonedas.getString(claveTicker.c_str(), "");
    String id = prefsMonedas.getString(claveId.c_str(), "");


    strncpy(monedasExtra[i].ticker, ticker.c_str(), sizeof(monedasExtra[i].ticker) - 1);
    monedasExtra[i].ticker[sizeof(monedasExtra[i].ticker) - 1] = '\0';
    strncpy(monedasExtra[i].idCoingecko, id.c_str(), sizeof(monedasExtra[i].idCoingecko) - 1);
    monedasExtra[i].idCoingecko[sizeof(monedasExtra[i].idCoingecko) - 1] = '\0';


    monedasExtra[i].tenencia = prefsMonedas.getFloat(claveTen.c_str(), 0.0f);
    monedasExtra[i].esCripto = prefsMonedas.getBool(claveCripto.c_str(), true);
    monedasExtra[i].precioUSD = 0.0f;
    monedasExtra[i].precioMXN = 0.0f;
    monedasExtra[i].datosValidos = false; // se llena al pedir el precio actual
  }
}


void guardarMonedasExtraEnNVS() {
  prefsMonedas.putInt("total", totalMonedasExtra);
  for (int i = 0; i < totalMonedasExtra; i++) {
    String claveTicker = "tkr" + String(i);
    String claveId = "id" + String(i);
    String claveTen = "ten" + String(i);
    String claveCripto = "cri" + String(i);


    prefsMonedas.putString(claveTicker.c_str(), monedasExtra[i].ticker);
    prefsMonedas.putString(claveId.c_str(), monedasExtra[i].idCoingecko);
    prefsMonedas.putFloat(claveTen.c_str(), monedasExtra[i].tenencia);
    prefsMonedas.putBool(claveCripto.c_str(), monedasExtra[i].esCripto);
  }
}


// Consulta el precio actual de una moneda extra ya guardada (cripto via
// CoinGecko, fiat via Frankfurter) -- se usa al arrancar, para no mostrar
// "--" en las monedas que se restauraron desde NVS.
void actualizarPrecioMonedaExtraPorIndice(int idx) {
  if (idx < 0 || idx >= totalMonedasExtra) return;
  MonedaExtra &m = monedasExtra[idx];


  if (m.esCripto) {
    String url = String("https://api.coingecko.com/api/v3/simple/price?ids=") +
                 m.idCoingecko + "&vs_currencies=usd,mxn";
    String payload = httpGet(url);
    if (payload.length() == 0) return;


    DynamicJsonDocument doc(512);
    if (deserializeJson(doc, payload)) return;
    JsonObject obj = doc[m.idCoingecko];
    if (obj.isNull()) return;


    m.precioUSD = obj["usd"] | 0.0f;
    m.precioMXN = obj["mxn"] | 0.0f;
    m.datosValidos = true;
  } else {
    String url = String("https://api.frankfurter.dev/v1/latest?base=") +
                 m.ticker + "&symbols=MXN,USD";
    String payload = httpGet(url);
    if (payload.length() == 0) return;


    DynamicJsonDocument doc(512);
    if (deserializeJson(doc, payload)) return;
    if (doc["rates"]["MXN"].isNull() || doc["rates"]["USD"].isNull()) return;


    m.precioMXN = doc["rates"]["MXN"].as<float>();
    m.precioUSD = doc["rates"]["USD"].as<float>();
    m.datosValidos = true;
  }
}


void actualizarPreciosMonedasExtra() {
  for (int i = 0; i < totalMonedasExtra; i++) {
    actualizarPrecioMonedaExtraPorIndice(i);
    delay(300); // no saturar las APIs
  }
}


int buscarRedGuardada(const String &ssid) {
  for (int i = 0; i < totalRedesGuardadas; i++) {
    if (redesGuardadas[i].ssid == ssid) return i;
  }
  return -1;
}


void agregarORedGuardada(const String &ssid, const String &password) {
  int idx = buscarRedGuardada(ssid);
  if (idx >= 0) {
    redesGuardadas[idx].password = password;
  } else if (totalRedesGuardadas < MAX_REDES_GUARDADAS) {
    redesGuardadas[totalRedesGuardadas].ssid = ssid;
    redesGuardadas[totalRedesGuardadas].password = password;
    totalRedesGuardadas++;
  }
  guardarRedesGuardadasEnNVS();
}


// Borra una red guardada por indice. Solo se llama desde la pantalla de
// confirmacion "Borrar red?" -- nunca automaticamente por un fallo de
// conexion.
void eliminarRedGuardada(int idx) {
  if (idx < 0 || idx >= totalRedesGuardadas) return;
  for (int i = idx; i < totalRedesGuardadas - 1; i++) {
    redesGuardadas[i] = redesGuardadas[i + 1];
  }
  totalRedesGuardadas--;
  String claveSsid = "ssid" + String(totalRedesGuardadas);
  String clavePass = "pass" + String(totalRedesGuardadas);
  prefsRedes.remove(claveSsid.c_str());
  prefsRedes.remove(clavePass.c_str());
  guardarRedesGuardadasEnNVS();
}


// ============================================================================
// PANTALLA DE LISTA DE REDES WIFI (guardadas + otras)
// ============================================================================
bool esFilaWifiSeleccionable(int idx) {
  TipoFilaWifi t = filasVisuales[idx].tipo;
  return t != FILA_HEADER_GUARDADAS && t != FILA_HEADER_OTRAS;
}


int primeraFilaWifiSeleccionable() {
  for (int i = 0; i < totalFilasVisuales; i++) {
    if (esFilaWifiSeleccionable(i)) return i;
  }
  return 0;
}


void construirFilasVisuales() {
  totalFilasVisuales = 0;
  filasVisuales[totalFilasVisuales++] = { FILA_HEADER_GUARDADAS, -1 };
  for (int i = 0; i < totalRedesGuardadas; i++) {
    filasVisuales[totalFilasVisuales++] = { FILA_RED_GUARDADA, i };
  }
  filasVisuales[totalFilasVisuales++] = { FILA_HEADER_OTRAS, -1 };
  for (int i = 0; i < totalOtrasRedes; i++) {
    filasVisuales[totalFilasVisuales++] = { FILA_RED_OTRA, i };
  }


  if (wifiListaCursorVisual >= totalFilasVisuales || !esFilaWifiSeleccionable(wifiListaCursorVisual)) {
    wifiListaCursorVisual = primeraFilaWifiSeleccionable();
  }
}


// Recibe los resultados de un escaneo asincrono ya terminado: reparte las
// redes detectadas entre "ya guardadas, en rango" y "otras redes" (las que
// no estan guardadas)
void procesarResultadosEscaneo(int n) {
  totalOtrasRedes = 0;
  for (int i = 0; i < totalRedesGuardadas; i++) redGuardadaEnRango[i] = false;


  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    int idxGuardada = buscarRedGuardada(ssid);
    if (idxGuardada >= 0) {
      redGuardadaEnRango[idxGuardada] = true;
    } else if (totalOtrasRedes < MAX_OTRAS_REDES) {
      otrasRedes[totalOtrasRedes].ssid = ssid;
      otrasRedes[totalOtrasRedes].rssi = WiFi.RSSI(i);
      otrasRedes[totalOtrasRedes].auth = WiFi.encryptionType(i);
      totalOtrasRedes++;
    }
  }
  WiFi.scanDelete();
  construirFilasVisuales();
}


void entrarModoWifiLista() {
  // Las redes guardadas se muestran de inmediato (no dependen del escaneo).
  // "Otras redes" se llena cuando el escaneo asincrono termine; mientras
  // tanto los bullets de las guardadas parpadean en verde ("buscando").
  totalOtrasRedes = 0;
  for (int i = 0; i < totalRedesGuardadas; i++) redGuardadaEnRango[i] = false;
  construirFilasVisuales();
  wifiListaCursorVisual = primeraFilaWifiSeleccionable();
  wifiListaScrollFila = 0;


  wifiEscaneando = true;
  wifiBlinkEstado = true;
  wifiBlinkTimer = millis();
  WiFi.scanNetworks(true); // escaneo asincrono, no bloquea los botones


  modoActual = MODO_WIFI_LISTA;
  dibujarPantallaActual();
}


void dibujarPantallaWifiLista() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  const int FILA_H = 26;
  const int VISIBLES = 7;
  const int Y_BASE = 22;


  if (wifiListaCursorVisual < wifiListaScrollFila) wifiListaScrollFila = wifiListaCursorVisual;
  if (wifiListaCursorVisual >= wifiListaScrollFila + VISIBLES) wifiListaScrollFila = wifiListaCursorVisual - VISIBLES + 1;


  // Si justo arriba de la fila seleccionada hay un encabezado de seccion,
  // procurar que tambien quede visible (asi al llegar al inicio de una
  // seccion se ve su titulo, en vez de quedar tapado arriba de la pantalla)
  if (wifiListaCursorVisual > 0) {
    TipoFilaWifi tipoAnterior = filasVisuales[wifiListaCursorVisual - 1].tipo;
    bool anteriorEsHeader = (tipoAnterior == FILA_HEADER_GUARDADAS || tipoAnterior == FILA_HEADER_OTRAS);
    if (anteriorEsHeader && wifiListaScrollFila > wifiListaCursorVisual - 1) {
      wifiListaScrollFila = wifiListaCursorVisual - 1;
    }
  }
  if (wifiListaScrollFila < 0) wifiListaScrollFila = 0;


  for (int fila = 0; fila < VISIBLES; fila++) {
    int idx = wifiListaScrollFila + fila;
    if (idx >= totalFilasVisuales) break;


    int y = Y_BASE + fila * FILA_H;
    FilaWifiVisual f = filasVisuales[idx];
    bool sel = (idx == wifiListaCursorVisual);


    if (f.tipo == FILA_HEADER_GUARDADAS || f.tipo == FILA_HEADER_OTRAS) {
      tft.setTextFont(2);
      tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
      tft.drawString(f.tipo == FILA_HEADER_GUARDADAS ? "Redes guardadas" : "Otras redes", CX, y);
      continue;
    }


    if (sel) tft.fillRoundRect(15, y - FILA_H / 2 + 2, 210, FILA_H - 4, 6, TFT_DARKGREY);


    const int CX_BULLET = 30;
    char nombre[33]; // hasta 32 caracteres de SSID + terminador


    if (f.tipo == FILA_RED_GUARDADA) {
      int i = f.indiceRed;
      bool conectada = (WiFi.status() == WL_CONNECTED && WiFi.SSID() == redesGuardadas[i].ssid);
      uint16_t colorBullet;
      bool relleno = true;


      if (conectada) {
        colorBullet = TFT_GREEN;              // conectada ahora mismo
      } else if (wifiEscaneando) {
        colorBullet = TFT_GREEN;               // buscando: parpadea en verde
        relleno = wifiBlinkEstado;
      } else if (redGuardadaEnRango[i]) {
        colorBullet = TFT_LIGHTGREY;           // en rango, pero no conectada
      } else {
        colorBullet = TFT_RED;                 // fuera de alcance
      }


      if (relleno) tft.fillCircle(CX_BULLET, y, 5, colorBullet);
      else tft.drawCircle(CX_BULLET, y, 5, colorBullet);


      strncpy(nombre, redesGuardadas[i].ssid.c_str(), sizeof(nombre) - 1);
      nombre[sizeof(nombre) - 1] = '\0';
    } else { // FILA_RED_OTRA
      int i = f.indiceRed;
      tft.drawCircle(CX_BULLET, y, 5, TFT_LIGHTGREY); // circulo hueco (no guardada)
      strncpy(nombre, otrasRedes[i].ssid.c_str(), sizeof(nombre) - 1);
      nombre[sizeof(nombre) - 1] = '\0';
    }


    if (strlen(nombre) > 16) {
      nombre[15] = '.';
      nombre[16] = '\0';
    }
    tft.setTextFont(2);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(TFT_WHITE, sel ? TFT_DARKGREY : TFT_BLACK);
    tft.drawString(nombre, CX_BULLET + 14, y);
    tft.setTextDatum(MC_DATUM);
  }
}


void moverCursorWifiLista(int dir) {
  if (totalFilasVisuales == 0) return;
  int intentos = 0;
  do {
    wifiListaCursorVisual = (wifiListaCursorVisual + dir + totalFilasVisuales) % totalFilasVisuales;
    intentos++;
  } while (!esFilaWifiSeleccionable(wifiListaCursorVisual) && intentos < totalFilasVisuales);
  dibujarPantallaActual();
}


void entrarModoPassword();  // adelanto, definida mas abajo


void conectarARed(const String &ssid, const String &password, bool guardarSiConecta) {
  mostrarMensaje("Conectando...", ssid.c_str());
  WiFi.disconnect();
  delay(100);
  WiFi.begin(ssid.c_str(), password.c_str());


  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 15000) {
    delay(300);
  }


  // No basta con status()==WL_CONNECTED: con una contraseña incorrecta el
  // ESP32 a veces reporta ese estado de forma transitoria. Exigir tambien
  // una IP valida evita guardar/aceptar una red a la que en realidad no
  // se llego a conectar.
  bool conectadoOk = (WiFi.status() == WL_CONNECTED) &&
                      (WiFi.localIP() != IPAddress(0, 0, 0, 0));


  if (conectadoOk) {
    if (guardarSiConecta) agregarORedGuardada(ssid, password);
    modoActual = MODO_AJUSTES_MENU;
    ajustesFila = 0;
    dibujarPantallaActual();
  } else {
    // Cortar el intento fallido antes de re-escanear: dejar el intento a
    // medias puede interferir con el escaneo siguiente y hacer que
    // "Otras redes" aparezca vacio.
    WiFi.disconnect();
    mostrarMensaje("Error", "No se pudo conectar");
    delay(1500);
    entrarModoWifiLista(); // vuelve a la lista y re-escanea
  }
}


void seleccionarFilaWifiLista() {
  if (totalFilasVisuales == 0) return;
  FilaWifiVisual f = filasVisuales[wifiListaCursorVisual];


  if (f.tipo == FILA_RED_GUARDADA) {
    int i = f.indiceRed;
    bool conectada = (WiFi.status() == WL_CONNECTED && WiFi.SSID() == redesGuardadas[i].ssid);
    if (conectada) return; // ya conectada: no hace nada
    conectarARed(redesGuardadas[i].ssid, redesGuardadas[i].password, false);
  } else if (f.tipo == FILA_RED_OTRA) {
    wifiSeleccionadoOtra = f.indiceRed;
    entrarModoPassword();
  }
}


// ============================================================================
// PANTALLA DE CONFIRMACION "Borrar red?" (mantener SELECT sobre una
// red guardada, en la lista de redes WiFi)
// ============================================================================
void entrarModoBorrarRed(int idxGuardada) {
  wifiRedABorrar = idxGuardada;
  borrarCursor = 1; // arranca en "cancelar" para evitar borrados accidentales
  modoActual = MODO_WIFI_BORRAR;
  dibujarPantallaActual();
}


void dibujarPantallaBorrarRed() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(4);
  tft.drawString("Borrar red?", CX, 60);


  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  tft.setTextFont(2);
  String nombre = (wifiRedABorrar >= 0 && wifiRedABorrar < totalRedesGuardadas)
                    ? redesGuardadas[wifiRedABorrar].ssid : "";
  if (nombre.length() > 20) nombre = nombre.substring(0, 19) + ".";
  tft.drawString(nombre, CX, 90);


  const int Y_BOTONES = 150;
  const int SEP = 32;
  const int RADIO_BOTON = 18;
  int xCheck = CX - SEP;
  int xCancel = CX + SEP;


  bool checkSel = (borrarCursor == 0);
  bool cancelSel = (borrarCursor == 1);


  if (checkSel) tft.fillCircle(xCheck, Y_BOTONES, RADIO_BOTON, TFT_DARKGREY);
  tft.drawCircle(xCheck, Y_BOTONES, RADIO_BOTON, TFT_LIGHTGREY);
  dibujarIconoAceptar(xCheck, Y_BOTONES, TFT_GREEN);


  if (cancelSel) tft.fillCircle(xCancel, Y_BOTONES, RADIO_BOTON, TFT_DARKGREY);
  tft.drawCircle(xCancel, Y_BOTONES, RADIO_BOTON, TFT_LIGHTGREY);
  dibujarIconoCancelar(xCancel, Y_BOTONES, TFT_RED);
}


// Vuelve a la lista de redes, reconstruyendo las filas visuales por si el
// numero de redes guardadas cambio (al borrar una)
void salirDeBorrarRed() {
  modoActual = MODO_WIFI_LISTA;
  construirFilasVisuales();
  dibujarPantallaActual();
}


void confirmarBorrarRed() {
  if (borrarCursor == 0) {
    eliminarRedGuardada(wifiRedABorrar);
  }
  salirDeBorrarRed();
}


// ============================================================================
// PANTALLA DE CONFIRMACION "Borrar moneda?" (mismos mecanismos que
// "Borrar red?": Izquierda/Derecha mueven el cursor entre ✔/✗, SELECT
// confirma la opcion resaltada)
// ============================================================================
void eliminarMonedaExtra(int idx) {
  if (idx < 0 || idx >= totalMonedasExtra) return;
  for (int i = idx; i < totalMonedasExtra - 1; i++) {
    monedasExtra[i] = monedasExtra[i + 1];
  }
  totalMonedasExtra--;


  // limpiar las claves del ultimo slot que ya no se usa
  prefsMonedas.remove(("tkr" + String(totalMonedasExtra)).c_str());
  prefsMonedas.remove(("id" + String(totalMonedasExtra)).c_str());
  prefsMonedas.remove(("ten" + String(totalMonedasExtra)).c_str());
  prefsMonedas.remove(("cri" + String(totalMonedasExtra)).c_str());
  guardarMonedasExtraEnNVS();
}


void entrarModoBorrarMoneda(int idxExtra) {
  monedaABorrar = idxExtra;
  borrarMonedaCursor = 1; // arranca en "cancelar" para evitar borrados accidentales
  modoActual = MODO_BORRAR_MONEDA;
  dibujarPantallaActual();
}


void dibujarPantallaBorrarMoneda() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(4);
  tft.drawString("Borrar moneda?", CX, 60);


  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  tft.setTextFont(2);
  const char* nombre = (monedaABorrar >= 0 && monedaABorrar < totalMonedasExtra)
                          ? monedasExtra[monedaABorrar].ticker : "";
  tft.drawString(nombre, CX, 90);


  const int Y_BOTONES = 150;
  const int SEP = 32;
  const int RADIO_BOTON = 18;
  int xCheck = CX - SEP;
  int xCancel = CX + SEP;


  bool checkSel = (borrarMonedaCursor == 0);
  bool cancelSel = (borrarMonedaCursor == 1);


  if (checkSel) tft.fillCircle(xCheck, Y_BOTONES, RADIO_BOTON, TFT_DARKGREY);
  tft.drawCircle(xCheck, Y_BOTONES, RADIO_BOTON, TFT_LIGHTGREY);
  dibujarIconoAceptar(xCheck, Y_BOTONES, TFT_GREEN);


  if (cancelSel) tft.fillCircle(xCancel, Y_BOTONES, RADIO_BOTON, TFT_DARKGREY);
  tft.drawCircle(xCancel, Y_BOTONES, RADIO_BOTON, TFT_LIGHTGREY);
  dibujarIconoCancelar(xCancel, Y_BOTONES, TFT_RED);
}


// Vuelve a la pantalla de Lista (Cantidad/Precio/Total, la que estuviera
// activa) y reinicia la seleccion de moneda extra, por si el numero de
// monedas cambio al borrar una
void salirDeBorrarMoneda() {
  modoActual = MODO_LISTA;
  monedaSeleccionada = -1;
  listaScrollFila = 0;
  dibujarPantallaActual();
}


void confirmarBorrarMoneda() {
  if (borrarMonedaCursor == 0) {
    eliminarMonedaExtra(monedaABorrar);
  }
  salirDeBorrarMoneda();
}


// ============================================================================
// PANTALLA DE TECLADO PARA LA CONTRASEÑA WIFI
// ============================================================================
const char** filasPaginaActual() {
  return (pwPagina == 0) ? PAGINA_LETRAS : PAGINA_SIMBOLOS;
}


int totalFilasPaginaActual() {
  return (pwPagina == 0) ? PAGINA_LETRAS_FILAS : PAGINA_SIMBOLOS_FILAS;
}


int obtenerNumColumnas(int fila) {
  return strlen(filasPaginaActual()[fila]);
}


char obtenerCaracterCrudo(int fila, int col) {
  return filasPaginaActual()[fila][col];
}


char obtenerCaracter(int fila, int col) {
  char c = obtenerCaracterCrudo(fila, col);
  if (pwPagina == 0 && pwMayusEstado != MAYUS_OFF && c >= 'a' && c <= 'z') c = c - 'a' + 'A';
  return c;
}


void entrarModoPassword() {
  passwordBuffer[0] = '\0';
  passwordLen = 0;
  pwPagina = 0;
  pwCursorFila = 0;
  pwCursorCol = 0;
  pwMayusEstado = MAYUS_OFF;
  modoActual = MODO_WIFI_PASSWORD;
  dibujarPantallaActual();
}


void dibujarPantallaPassword() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(2);
  String mostrar = String(passwordBuffer);
  const int MAX_VISIBLE = 26;
  if (mostrar.length() > MAX_VISIBLE) {
    mostrar = mostrar.substring(mostrar.length() - MAX_VISIBLE);
  }
  tft.drawString(mostrar.length() ? mostrar : "(vacio)", CX, 18);


  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  String ssidMostrar = (wifiSeleccionadoOtra >= 0) ? otrasRedes[wifiSeleccionadoOtra].ssid : "";
  if (ssidMostrar.length() > 20) ssidMostrar = ssidMostrar.substring(0, 19) + ".";
  tft.drawString(ssidMostrar, CX, 34);


  const int Y0 = 54;
  const int CELL_H = 26;
  int totalFilas = totalFilasPaginaActual();


  // Sin scroll: cada pagina cabe completa. Cada fila se centra por su
  // cuenta segun su propio ancho, asi las filas mas cortas (con teclas de
  // control) quedan centradas en vez de pegadas a un borde, y de paso se
  // evita que queden recortadas por la curva de la pantalla redonda.
  for (int fila = 0; fila < totalFilas; fila++) {
    int numCols = obtenerNumColumnas(fila);
    if (numCols == 0) continue; // fila sin usar (ej. la ultima de simbolos)


    int y = Y0 + fila * (CELL_H + 2);
    int anchoFila = numCols * TECLADO_CELL_W;
    int xInicio = CX - anchoFila / 2;


    for (int col = 0; col < numCols; col++) {
      int x = xInicio + col * TECLADO_CELL_W;


      bool resaltada = (fila == pwCursorFila && col == pwCursorCol);
      if (resaltada) {
        tft.fillRoundRect(x + 1, y + 1, TECLADO_CELL_W - 2, CELL_H - 2, 4, TFT_DARKGREY);
      }
      tft.drawRoundRect(x, y, TECLADO_CELL_W, CELL_H, 4, TFT_LIGHTGREY);


      int cx = x + TECLADO_CELL_W / 2;
      int cy = y + CELL_H / 2;


      char cRaw = obtenerCaracterCrudo(fila, col);
      tft.setTextColor(TFT_WHITE, resaltada ? TFT_DARKGREY : TFT_BLACK);


      if (cRaw == '\x01') {
        tft.setTextFont(1);
        const char* etiqueta = (pwMayusEstado == MAYUS_OFF) ? "az"
                             : (pwMayusEstado == MAYUS_UNA_VEZ) ? "Az"
                             : "AZ";
        tft.drawString(etiqueta, cx, cy);
      } else if (cRaw == '\x03') {
        tft.setTextFont(1);
        tft.drawString("<-", cx, cy);
      } else if (cRaw == '\x04') {
        dibujarIconoAceptar(cx, cy, TFT_GREEN);
      } else if (cRaw == '\x05') {
        dibujarIconoCancelar(cx, cy, TFT_RED);
      } else if (cRaw == '\x06') {
        tft.setTextFont(1);
        tft.drawString("&*", cx, cy);
      } else if (cRaw == '\x07') {
        tft.setTextFont(1);
        tft.drawString("ab", cx, cy);
      } else {
        char c = obtenerCaracter(fila, col);
        char txt[2] = { c, '\0' };
        tft.setTextFont(2);
        tft.drawString(txt, cx, cy);
      }
    }
  }
}


void moverCursorPassword(int dFila, int dCol) {
  int totalFilas = totalFilasPaginaActual();
  int intentos = 0;
  int nuevaFila = pwCursorFila;
  int nuevaCol = pwCursorCol;


  if (dFila != 0) {
    do {
      nuevaFila = (nuevaFila + dFila + totalFilas) % totalFilas;
      intentos++;
    } while (obtenerNumColumnas(nuevaFila) == 0 && intentos < totalFilas);
    int numCols = obtenerNumColumnas(nuevaFila);
    if (nuevaCol >= numCols) nuevaCol = numCols - 1;
  } else {
    int numCols = obtenerNumColumnas(nuevaFila);
    nuevaCol = (pwCursorCol + dCol + numCols) % numCols;
  }


  pwCursorFila = nuevaFila;
  pwCursorCol = nuevaCol;
  dibujarPantallaActual();
}


void confirmarTeclaPassword() {
  char cRaw = obtenerCaracterCrudo(pwCursorFila, pwCursorCol);


  switch (cRaw) {
    case '\x01':
      pwMayusEstado = (pwMayusEstado + 1) % 3;
      dibujarPantallaActual();
      return;
    case '\x03':
      if (passwordLen > 0) {
        passwordBuffer[--passwordLen] = '\0';
        dibujarPantallaActual();
      }
      return;
    case '\x04':
      if (wifiSeleccionadoOtra >= 0) {
        conectarARed(otrasRedes[wifiSeleccionadoOtra].ssid, String(passwordBuffer), true);
      }
      return;
    case '\x05':
      passwordBuffer[0] = '\0';
      passwordLen = 0;
      modoActual = MODO_WIFI_LISTA;
      dibujarPantallaActual();
      return;
    case '\x06': // ir a la pagina de simbolos
      pwPagina = 1;
      pwCursorFila = 0;
      pwCursorCol = 0;
      dibujarPantallaActual();
      return;
    case '\x07': // volver a la pagina de letras/numeros
      pwPagina = 0;
      pwCursorFila = 0;
      pwCursorCol = 0;
      dibujarPantallaActual();
      return;
    default: {
      char c = obtenerCaracter(pwCursorFila, pwCursorCol); // aplica mayusculas si corresponde
      if (passwordLen < (int)sizeof(passwordBuffer) - 1) {
        passwordBuffer[passwordLen++] = c;
        passwordBuffer[passwordLen] = '\0';
        // Mayus de un solo uso: se consume despues de escribir un caracter.
        // Bloq Mayus (bloqueado) se mantiene hasta que se apague a mano.
        if (pwMayusEstado == MAYUS_UNA_VEZ) pwMayusEstado = MAYUS_OFF;
        dibujarPantallaActual();
      }
      return;
    }
  }
}


void entrarModoAjustes() {
  modoActual = MODO_AJUSTES;
  dibujarPantallaActual();
}


void entrarModoAjustesMenu() {
  ajustesFila = 0;
  modoActual = MODO_AJUSTES_MENU;
  dibujarPantallaActual();
}


// (la edicion de montos ahora usa la pantalla compartida de agregar/editar
// monto, ver entrarModoEditarMonto mas abajo)


// ============================================================================
// PANTALLA DE MEMORIA (grafica de pastel: RAM usada vs libre)
// ============================================================================
// Dibuja un sector de pastel entre dos angulos (grados, 0 = arriba,
// sentido horario) rellenando triangulos delgados desde el centro.
// Es una tecnica portable que no depende de que la version de TFT_eSPI
// instalada tenga (o no) un metodo fillArc propio.
void dibujarSectorPastel(int cx, int cy, int radio, float anguloInicio, float anguloFin, uint16_t color) {
  for (float a = anguloInicio; a < anguloFin; a += 2.0f) {
    float a2 = min(a + 2.0f, anguloFin);
    float rad1 = (a - 90.0f) * DEG_TO_RAD;
    float rad2 = (a2 - 90.0f) * DEG_TO_RAD;
    int x1 = cx + (int)(cos(rad1) * radio);
    int y1 = cy + (int)(sin(rad1) * radio);
    int x2 = cx + (int)(cos(rad2) * radio);
    int y2 = cy + (int)(sin(rad2) * radio);
    tft.fillTriangle(cx, cy, x1, y1, x2, y2, color);
  }
}


void dibujarPantallaMemoria() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);


  uint32_t totalRAM = ESP.getHeapSize();
  uint32_t libreRAM = ESP.getFreeHeap();
  uint32_t usadaRAM = (totalRAM > libreRAM) ? (totalRAM - libreRAM) : 0;
  float pctUsado = (totalRAM > 0) ? (100.0f * usadaRAM / totalRAM) : 0;
  float anguloUsado = pctUsado * 3.6f; // 100% = 360 grados


  const int CX_PIE = CX;
  const int CY_PIE = 105;
  const int RADIO = 66;


  if (anguloUsado > 0)   dibujarSectorPastel(CX_PIE, CY_PIE, RADIO, 0, anguloUsado, TFT_BLUE);
  if (anguloUsado < 360) dibujarSectorPastel(CX_PIE, CY_PIE, RADIO, anguloUsado, 360, TFT_BLACK);
  tft.drawCircle(CX_PIE, CY_PIE, RADIO, TFT_WHITE);


  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(4);
  tft.drawString("Memoria", CX, 20);


  char pctTexto[8];
  snprintf(pctTexto, sizeof(pctTexto), "%.0f%%", pctUsado);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextFont(2);
  tft.drawString(pctTexto, CX_PIE, CY_PIE);


  char bufUsado[24];
  snprintf(bufUsado, sizeof(bufUsado), "Usada: %lu KB", (unsigned long)(usadaRAM / 1024));
  tft.setTextColor(TFT_BLUE, TFT_BLACK);
  tft.drawString(bufUsado, CX, 192);


  char bufLibre[24];
  snprintf(bufLibre, sizeof(bufLibre), "Libre: %lu KB", (unsigned long)(libreRAM / 1024));
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(bufLibre, CX, 208);
}


void entrarModoMemoria() {
  modoActual = MODO_MEMORIA;
  dibujarPantallaActual();
}


// ============================================================================
// DESPACHADOR DE PANTALLA ACTUAL
// ============================================================================
void dibujarPantallaActual() {
  if (modoActual == MODO_PRECIO) dibujarPantallaPrecio();
  else if (modoActual == MODO_GRAFICO) dibujarPantallaGrafico();
  else if (modoActual == MODO_AJUSTES) dibujarPantallaAjustes();
  else if (modoActual == MODO_AJUSTES_MENU) dibujarPantallaAjustesMenu();
  else if (modoActual == MODO_WIFI_LISTA) dibujarPantallaWifiLista();
  else if (modoActual == MODO_WIFI_PASSWORD) dibujarPantallaPassword();
  else if (modoActual == MODO_WIFI_BORRAR) dibujarPantallaBorrarRed();
  else if (modoActual == MODO_MEMORIA) dibujarPantallaMemoria();
  else if (modoActual == MODO_LISTA) dibujarPantallaLista();
  else if (modoActual == MODO_AGREGAR_MONEDA) dibujarPantallaAgregarMoneda();
  else if (modoActual == MODO_AGREGAR_MONEDA_MONTO) dibujarPantallaAgregarMonto();
  else if (modoActual == MODO_BORRAR_MONEDA) dibujarPantallaBorrarMoneda();
  else dibujarPantallaMonto();
}


// ============================================================================
// ACCIONES DE NAVEGACION
// ============================================================================
// Vertical (Arriba/Abajo): cambia el TIPO de ventana (precio / grafico /
// monto) para la moneda actual, preservando el indice de moneda al pasar
// de una a otra (con el ajuste de siempre para la pagina "Total" de monto).
void cambiarTipoVentana(int dir) {
  if (modoActual == MODO_PRECIO) {
    modoActual = (dir > 0) ? MODO_GRAFICO : MODO_MONTO;
    if (modoActual == MODO_GRAFICO) graficoIndex = monedaIndex;
    else montoIndex = monedaIndex;
  } else if (modoActual == MODO_GRAFICO) {
    modoActual = (dir > 0) ? MODO_MONTO : MODO_PRECIO;
    if (modoActual == MODO_MONTO) montoIndex = graficoIndex;
    else monedaIndex = graficoIndex;
  } else { // MODO_MONTO
    modoActual = (dir > 0) ? MODO_PRECIO : MODO_GRAFICO;
    if (modoActual == MODO_PRECIO) monedaIndex = montoIndex;
    else graficoIndex = montoIndex;
  }
  dibujarPantallaActual();
}


// Horizontal (Izquierda/Derecha): cambia de MONEDA dentro del tipo de
// ventana actual. Al pasar la ultima moneda hacia la derecha se sale a
// "Todas las monedas"; al pasar la primera hacia la izquierda se entra a
// Configuracion. Desde esas dos pantallas, Izquierda/Derecha regresa al
// carrusel de monedas o sigue hacia la otra.
void moverCarrusel(int dir) {
  if (modoActual == MODO_PRECIO) {
    int nuevo = monedaIndex + dir;
    if (nuevo >= NUM_MONEDAS) {
      modoAntesDeCarrusel = MODO_PRECIO;
      modoActual = MODO_LISTA;
      listaEstado = 0;
      monedaSeleccionada = -1;
      listaScrollFila = 0;
    } else if (nuevo < 0) {
      modoAntesDeCarrusel = MODO_PRECIO;
      entrarModoAjustes();
    } else {
      monedaIndex = nuevo;
      mostrarMXNenCripto = false;
    }
  } else if (modoActual == MODO_GRAFICO) {
    int nuevo = graficoIndex + dir;
    if (nuevo >= NUM_MONEDAS) {
      modoAntesDeCarrusel = MODO_GRAFICO;
      modoActual = MODO_LISTA;
      listaEstado = 0;
      monedaSeleccionada = -1;
      listaScrollFila = 0;
    } else if (nuevo < 0) {
      modoAntesDeCarrusel = MODO_GRAFICO;
      entrarModoAjustes();
    } else {
      graficoIndex = nuevo;
    }
  } else if (modoActual == MODO_MONTO) {
    int nuevo = montoIndex + dir;
    if (nuevo >= NUM_MONEDAS) {
      modoAntesDeCarrusel = MODO_MONTO;
      modoActual = MODO_LISTA;
      listaEstado = 0;
      monedaSeleccionada = -1;
      listaScrollFila = 0;
    } else if (nuevo < 0) {
      modoAntesDeCarrusel = MODO_MONTO;
      entrarModoAjustes();
    } else {
      montoIndex = nuevo;
    }
  } else if (modoActual == MODO_LISTA) {
    if (dir > 0) {
      entrarModoAjustes();
    } else {
      // Vuelve a la ultima moneda, en el MISMO tipo de ventana que estaba
      // activo antes de llegar a "Todas las monedas" (no siempre Precio)
      modoActual = modoAntesDeCarrusel;
      if (modoActual == MODO_PRECIO) { monedaIndex = NUM_MONEDAS - 1; mostrarMXNenCripto = false; }
      else if (modoActual == MODO_GRAFICO) graficoIndex = NUM_MONEDAS - 1;
      else montoIndex = NUM_MONEDAS - 1; // MODO_MONTO
    }
  } else if (modoActual == MODO_AJUSTES) {
    if (dir > 0) {
      // Vuelve a la primera moneda, en el MISMO tipo de ventana que estaba
      // activo antes de llegar a Configuracion (no siempre Precio)
      modoActual = modoAntesDeCarrusel;
      if (modoActual == MODO_PRECIO) { monedaIndex = 0; mostrarMXNenCripto = false; }
      else if (modoActual == MODO_GRAFICO) graficoIndex = 0;
      else montoIndex = 0; // MODO_MONTO
    } else {
      modoActual = MODO_LISTA;
      listaEstado = 0;
      monedaSeleccionada = -1;
      listaScrollFila = 0;
    }
  }
  dibujarPantallaActual();
}


void accionIzquierda() {
  if (modoActual == MODO_AJUSTES_MENU) { modoActual = MODO_AJUSTES; dibujarPantallaActual(); }
  else if (modoActual == MODO_WIFI_LISTA) { modoActual = MODO_AJUSTES_MENU; ajustesFila = 0; dibujarPantallaActual(); }
  else if (modoActual == MODO_WIFI_PASSWORD) moverCursorPassword(0, -1);
  else if (modoActual == MODO_WIFI_BORRAR) { borrarCursor = 1 - borrarCursor; dibujarPantallaActual(); }
  else if (modoActual == MODO_BORRAR_MONEDA) { borrarMonedaCursor = 1 - borrarMonedaCursor; dibujarPantallaActual(); }
  else if (modoActual == MODO_MEMORIA) { modoActual = MODO_AJUSTES_MENU; ajustesFila = 1; dibujarPantallaActual(); }
  else if (modoActual == MODO_AGREGAR_MONEDA) moverCursorAgregar(0, -1);
  else if (modoActual == MODO_AGREGAR_MONEDA_MONTO) moverCursorAgregarMonto(0, -1);
  else if (modoActual == MODO_LISTA && monedaSeleccionada >= 0) {
    monedaSeleccionada = -1; // quita la seleccion, sin cambiar de pantalla
    dibujarPantallaActual();
  }
  else moverCarrusel(-1);
}


void accionDerecha() {
  if (modoActual == MODO_AJUSTES_MENU) { /* sin funcion */ }
  else if (modoActual == MODO_WIFI_LISTA) { /* sin funcion */ }
  else if (modoActual == MODO_WIFI_PASSWORD) moverCursorPassword(0, 1);
  else if (modoActual == MODO_WIFI_BORRAR) { borrarCursor = 1 - borrarCursor; dibujarPantallaActual(); }
  else if (modoActual == MODO_BORRAR_MONEDA) { borrarMonedaCursor = 1 - borrarMonedaCursor; dibujarPantallaActual(); }
  else if (modoActual == MODO_MEMORIA) { /* sin funcion */ }
  else if (modoActual == MODO_AGREGAR_MONEDA) moverCursorAgregar(0, 1);
  else if (modoActual == MODO_AGREGAR_MONEDA_MONTO) moverCursorAgregarMonto(0, 1);
  else moverCarrusel(1);
}


void accionArriba() {
  if (modoActual == MODO_AJUSTES_MENU) { ajustesFila = (ajustesFila + 2 - 1) % 2; dibujarPantallaActual(); }
  else if (modoActual == MODO_AJUSTES) { /* sin funcion: pantalla simple, sin menu */ }
  else if (modoActual == MODO_WIFI_LISTA) moverCursorWifiLista(-1);
  else if (modoActual == MODO_WIFI_PASSWORD) moverCursorPassword(-1, 0);
  else if (modoActual == MODO_WIFI_BORRAR) { /* sin funcion */ }
  else if (modoActual == MODO_BORRAR_MONEDA) { /* sin funcion */ }
  else if (modoActual == MODO_MEMORIA) { /* sin funcion */ }
  else if (modoActual == MODO_LISTA) {
    if (monedaSeleccionada > 0) {
      monedaSeleccionada--;
      dibujarPantallaActual();
    } else if (monedaSeleccionada == 0) {
      monedaSeleccionada = -1; // vuelve a mostrar las monedas fijas completas
      dibujarPantallaActual();
    }
  }
  else if (modoActual == MODO_AGREGAR_MONEDA) moverCursorAgregar(-1, 0);
  else if (modoActual == MODO_AGREGAR_MONEDA_MONTO) moverCursorAgregarMonto(-1, 0);
  else cambiarTipoVentana(-1);
}


void accionAbajo() {
  if (modoActual == MODO_AJUSTES_MENU) { ajustesFila = (ajustesFila + 1) % 2; dibujarPantallaActual(); }
  else if (modoActual == MODO_AJUSTES) { /* sin funcion: pantalla simple, sin menu */ }
  else if (modoActual == MODO_WIFI_LISTA) moverCursorWifiLista(1);
  else if (modoActual == MODO_WIFI_PASSWORD) moverCursorPassword(1, 0);
  else if (modoActual == MODO_WIFI_BORRAR) { /* sin funcion */ }
  else if (modoActual == MODO_BORRAR_MONEDA) { /* sin funcion */ }
  else if (modoActual == MODO_MEMORIA) { /* sin funcion */ }
  else if (modoActual == MODO_LISTA) {
    if (monedaSeleccionada < totalMonedasTodas() - 1) {
      monedaSeleccionada++;
      dibujarPantallaActual();
    }
  }
  else if (modoActual == MODO_AGREGAR_MONEDA) moverCursorAgregar(1, 0);
  else if (modoActual == MODO_AGREGAR_MONEDA_MONTO) moverCursorAgregarMonto(1, 0);
  else cambiarTipoVentana(1);
}


void accionSelectCorto() {
  if (modoActual == MODO_AJUSTES) {
    entrarModoAjustesMenu();
  } else if (modoActual == MODO_AJUSTES_MENU) {
    if (ajustesFila == 0) entrarModoWifiLista();
    else entrarModoMemoria();
  } else if (modoActual == MODO_WIFI_LISTA) {
    seleccionarFilaWifiLista();
  } else if (modoActual == MODO_WIFI_PASSWORD) {
    confirmarTeclaPassword();
  } else if (modoActual == MODO_WIFI_BORRAR) {
    confirmarBorrarRed();
  } else if (modoActual == MODO_BORRAR_MONEDA) {
    confirmarBorrarMoneda();
  } else if (modoActual == MODO_MEMORIA) {
    /* sin funcion: es solo informativa, se sale con IZQUIERDA */
  } else if (modoActual == MODO_AGREGAR_MONEDA) {
    confirmarTeclaAgregar();
  } else if (modoActual == MODO_AGREGAR_MONEDA_MONTO) {
    confirmarTeclaAgregarMonto();
  } else if (modoActual == MODO_LISTA) {
    unsigned long ahora = millis();
    bool esDobleClic = (ahora - ultimoClicListaMillis) < DOBLE_CLIC_MS;
    ultimoClicListaMillis = ahora;


    // El doble clic solo borra monedas EXTRA (indice >= NUM_MONEDAS); las
    // 7 fijas no se pueden borrar, asi que un doble clic sobre ellas
    // simplemente se comporta como un clic normal (cicla de pantalla).
    if (esDobleClic && monedaSeleccionada >= NUM_MONEDAS) {
      ultimoClicListaMillis = 0; // evita que un tercer clic rapido se cuente como otro doble clic
      entrarModoBorrarMoneda(monedaSeleccionada - NUM_MONEDAS);
    } else {
      // Cicla Cantidad -> Precios (USD) -> Precios (MXN) -> Total -> Cantidad
      listaEstado = (listaEstado + 1) % 4;
      dibujarPantallaActual();
    }
  } else {
    /* MODO_PRECIO / MODO_GRAFICO / MODO_MONTO: sin funcion. La navegacion
       ya queda cubierta por Izquierda/Derecha (moneda) y Arriba/Abajo
       (tipo de ventana); mantener pulsado SELECT conserva sus funciones
       (MXN temporal en precio, editar monto). */
  }
}


void accionSelectLargoInicio() {
  if (modoActual == MODO_PRECIO && monedas[monedaIndex].esCripto) {
    mostrarMXNenCripto = true;
    dibujarPantallaActual();
  } else if (modoActual == MODO_LISTA && listaEstado == 0) {
    if (monedaSeleccionada >= 0) {
      entrarModoEditarMonto(monedaSeleccionada);
    } else {
      entrarModoAgregarMoneda();
    }
  } else if (modoActual == MODO_WIFI_LISTA) {
    if (wifiListaCursorVisual >= 0 && wifiListaCursorVisual < totalFilasVisuales) {
      FilaWifiVisual f = filasVisuales[wifiListaCursorVisual];
      if (f.tipo == FILA_RED_GUARDADA) {
        entrarModoBorrarRed(f.indiceRed);
      }
    }
  } else if (modoActual == MODO_WIFI_PASSWORD) {
    char cRaw = obtenerCaracterCrudo(pwCursorFila, pwCursorCol);
    if (cRaw >= 'a' && cRaw <= 'z') {
      char mayus = cRaw - 'a' + 'A';
      if (passwordLen < (int)sizeof(passwordBuffer) - 1) {
        passwordBuffer[passwordLen++] = mayus;
        passwordBuffer[passwordLen] = '\0';
        dibujarPantallaActual();
      }
    }
  }
}


void accionSelectLargoFin() {
  if (mostrarMXNenCripto) {
    mostrarMXNenCripto = false;
    dibujarPantallaActual();
  }
}


// ============================================================================
// LECTURA DE BOTONES
// ============================================================================
BotonSimple btnLeft  = { BTN_LEFT,  false, false, 0 };
BotonSimple btnUp    = { BTN_UP,    false, false, 0 };
BotonSimple btnDown  = { BTN_DOWN,  false, false, 0 };
BotonSimple btnRight = { BTN_RIGHT, false, false, 0 };


// Devuelve true una sola vez, justo cuando el boton pasa de suelto a presionado
bool detectarPulsacion(BotonSimple &b) {
  bool lecturaCruda = (digitalRead(b.pin) == LOW);


  if (lecturaCruda != b.lecturaAnterior) {
    b.tiempoCambio = millis();
    b.lecturaAnterior = lecturaCruda;
  }


  if ((millis() - b.tiempoCambio) > DEBOUNCE_MS) {
    if (lecturaCruda != b.estadoEstable) {
      b.estadoEstable = lecturaCruda;
      if (b.estadoEstable) return true; // flanco de presion
    }
  }
  return false;
}


// SELECT necesita distinguir click corto vs. mantenido (long press)
bool selectEstadoEstable = false;
bool selectLecturaAnterior = false;
unsigned long selectTiempoCambio = 0;
unsigned long selectTiempoInicioPresion = 0;
bool selectLongPressDisparado = false;


void revisarBotonSelect() {
  bool lecturaCruda = (digitalRead(BTN_SELECT) == LOW);


  if (lecturaCruda != selectLecturaAnterior) {
    selectTiempoCambio = millis();
    selectLecturaAnterior = lecturaCruda;
  }


  if ((millis() - selectTiempoCambio) > DEBOUNCE_MS) {
    if (lecturaCruda != selectEstadoEstable) {
      selectEstadoEstable = lecturaCruda;


      if (selectEstadoEstable) {
        selectTiempoInicioPresion = millis();
        selectLongPressDisparado = false;
      } else {
        if (selectLongPressDisparado) {
          accionSelectLargoFin();
        } else {
          accionSelectCorto();
        }
      }
    }
  }


  if (selectEstadoEstable && !selectLongPressDisparado &&
      (millis() - selectTiempoInicioPresion) >= LONG_PRESS_MS) {
    selectLongPressDisparado = true;
    accionSelectLargoInicio();
  }
}


void revisarBotones() {
  if (detectarPulsacion(btnLeft))  accionIzquierda();
  if (detectarPulsacion(btnUp))    accionArriba();
  if (detectarPulsacion(btnDown))  accionAbajo();
  if (detectarPulsacion(btnRight)) accionDerecha();
  revisarBotonSelect();
}


// ============================================================================
// SETUP
// ============================================================================
void setup() {
  Serial.begin(115200);


  pinMode(BTN_LEFT,   INPUT_PULLUP);
  pinMode(BTN_UP,     INPUT_PULLUP);
  pinMode(BTN_SELECT, INPUT_PULLUP);
  pinMode(BTN_DOWN,   INPUT_PULLUP);
  pinMode(BTN_RIGHT,  INPUT_PULLUP);


  tft.init();
  tft.setRotation(0);
  tft.setSwapBytes(true);
  tft.fillScreen(TFT_BLACK);


  cargarTenenciasGuardadas();
  cargarRedesGuardadas();
  cargarMonedasExtraGuardadas();


  conectarWiFi();
  sincronizarHora();
  actualizarTodo();
  actualizarPreciosMonedasExtra();


  dibujarPantallaActual();
}


// ============================================================================
// LOOP
// ============================================================================
void loop() {
  revisarBotones();


  if (modoActual == MODO_WIFI_LISTA && wifiEscaneando) {
    int resultado = WiFi.scanComplete();
    if (resultado >= 0) {
      procesarResultadosEscaneo(resultado);
      wifiEscaneando = false;
      dibujarPantallaActual();
    } else if (resultado == WIFI_SCAN_FAILED) {
      wifiEscaneando = false;
      totalOtrasRedes = 0;
      construirFilasVisuales();
      dibujarPantallaActual();
    } else if (millis() - wifiBlinkTimer > 400) {
      wifiBlinkTimer = millis();
      wifiBlinkEstado = !wifiBlinkEstado;
      dibujarPantallaActual();
    }
  }


  if (millis() - lastFullUpdate >= UPDATE_INTERVAL_MS) {
    actualizarTodo();
    actualizarPreciosMonedasExtra();
    dibujarPantallaActual();
  }


  delay(10);
}
