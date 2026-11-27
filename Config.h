#pragma once

// =============================================================================
//  PARAMETROS AJUSTABLES DE CLONE DRUMS
//  Aqui estan todos los numeros que controlan el analisis. Si quieres afinar el
//  comportamiento, cambia el valor, guarda, sube el archivo a GitHub y vuelve a
//  compilar. No hace falta tocar nada mas.
// =============================================================================
namespace dc
{
struct Config
{
    // ---- aislamiento (bleed) -------------------------------------------------
    double isoWindowSec = 0.040;    // ventana de coincidencia: otro elemento a +-40 ms cuenta como "mezclado"
    float  isoThreshold = 0.12f;    // indice de aislamiento minimo (0 a 1) para conservar un golpe DEBIL

    // ---- tiempo minimo entre dos golpes de la misma banda (segundos) ---------
    double debounceLow  = 0.06;     // graves (kick)
    double debounceMid  = 0.05;     // medios (snare, clap, perc)
    double debounceHigh = 0.03;     // agudos (hats)

    // ---- limpieza por clase (Hz y milisegundos) ------------------------------
    double kickTailLpHz = 2500.0;   // Kick: paso bajo aplicado solo a la COLA...
    double kickTailStartMs = 50.0;  // ...a partir de estos ms (se conserva el click del ataque)
    double snareGateHz = 5000.0;    // Snare/Clap: por encima de esta frecuencia...
    double snareGateStartMs = 15.0; // ...los agudos se apagan a partir de estos ms
    double snareGateTauMs = 25.0;   // ...con esta rapidez de caida (menor = mas rapido)
    double hatHpHz = 220.0;         // Hats: paso alto firme (180-250 Hz) contra el subgrave del bombo
    double percHpHz = 100.0;        // Perc (congas, bongos...): fuera el subgrave
    double fadeInMs = 2.0;          // entrada suave en el cruce por cero (1-3 ms)

    // ---- mapa MIDI -----------------------------------------------------------
    double quantGrid = 0.25;        // rejilla de cuantizacion en pulsos: 0.25 = 1/16, 0.5 = 1/8, 0.125 = 1/32

    // ---- banco de 40 sonidos generados (cuota por categoria) -----------------
    int quotaKick = 10, quotaSnare = 8, quotaClap = 6;
    int quotaHat = 8, quotaHatOpen = 3;   // quotaHat incluye los abiertos (5 cerrados + 3 abiertos)
    int quotaConga = 4, quotaBongo = 4;   // 10 + 8 + 6 + 8 + 4 + 4 = 40
    int poolFactor = 3;                   // se generan 3 candidatos por cada sonido final y se eligen los mas parecidos
};

inline Config& config() { static Config c; return c; }
}
