# Especificaciones Técnicas y Arquitectura de Firmware

**Proyecto:** Chord\_Occupanther (M-VAVE FM1) **Versión:** 2 (actualizada con decisiones de diseño de gain staging y punto fijo)

---

## 1\. Objetivos y Resumen General

El firmware busca convertir el M-VAVE FM1 en un motor de acordes cromáticos especialmente pensado para trabajar en conjunción con controladores MIDI Keith McMillen 12Step.

* **Hardware Objetivo:** Microcontrolador Jieli AC79, tasa de muestreo de 44.1 Khz, sin FPU, aritmética de punto fijo Q15 (bus principal de mezcla en Q31).  
* **Controlador Principal:** Keith McMillen 12Step (MIDI In por canal configurable / OMNI).  
* **Base de Firmware:** Plantilla de desarrollo [Dinghy](https://github.com/zvenson/dinghy) para las funciones básicas, operando con un tamaño de bloque de aproximadamente 128 muestras (\~4 ms).

### Resumen de Mensajes MIDI a Implementar

* **Note On / Off (`0x9n` / `0x8n`):** Disparo de notas/polifonía. Se plantea un control estricto de nota única por mensaje (FIFO / last note priority con filtrado de rebote).  
* **Channel Pressure (`0xD0`):** Presión global / Aftertouch estándar.  
* **Pitch Bend (`0xE0`):** Derivado del movimiento de Tilt (inclinación) del pedal.  
* **Control Change (CC) (`0xB0`):** Mapeo libre para presión, tilt y pedal de expresión externo.  
* **Program Change (`0xC0`):** Cambio de presets o algoritmos.

---

## 2\. Arquitectura del Motor de Audio (4 Módulos Paralelos Independientes)

El corazón del sintetizador se compone de 4 motores de audio completamente independientes y paralelos, sin cruces ni mezclas intermedias entre los flujos de las distintas voces hasta la suma en el bus principal:

* **Canal 1:** Voice 1 $\rightarrow$ Osc 1 (VA) $\rightarrow$ Tilt EQ 1 $\rightarrow$ VCA 1 (Env AR 1\) $\rightarrow$ Pan 1 $\rightarrow$ FX Send 1  
* **Canal 2:** Voice 2 $\rightarrow$ Osc 2 (VA) $\rightarrow$ Tilt EQ 2 $\rightarrow$ VCA 2 (Env AR 2\) $\rightarrow$ Pan 2 $\rightarrow$ FX Send 2  
* **Canal 3:** Voice 3 $\rightarrow$ Osc 3 (VA) $\rightarrow$ Tilt EQ 3 $\rightarrow$ VCA 3 (Env AR 3\) $\rightarrow$ Pan 3 $\rightarrow$ FX Send 3  
* **Canal 4:** Voice 4 $\rightarrow$ Osc 4 $\rightarrow$ Tilt EQ 4 $\rightarrow$ VCA 4 (Env AR 4\) $\rightarrow$ Pan 4 $\rightarrow$ FX Send 4

**Bus principal de mezcla en Q31:** Toda acumulación (sumas de voces, retornos de FX) se realiza en acumuladores de 32 bits con signo (`int32_t` / aritmética Q31), con una única conversión saturada a Q15 en la salida del DAC. Esto aporta \+6 dB de headroom adicional y elimina el desbordamiento por acumulación. La compensación fija de la suma de voces es de **−12 dB (`>>2`)**, aplicada en el mezclador.

---

## 3\. Generación de Sonido: Virtual Analog (VA)

Se prescinde de motores FM y de la reproducción de muestras. Las 4 voces utilizan exclusivamente síntesis Virtual Analog (Simulación Analógica con Ondas Básicas):

* **Formas de Onda:** Generación de ondas clásicas (Saw, Square, Triangle, Sine).  
* **Control de Aliasing:** Mitigado mediante técnicas eficientes de banda limitada como PolyBLEP con corte a 14Khz o tablas de ondas pre-suavizadas a 44.1 Khz. Icorpora un filtro DC blocker de 1 polo a 2.5Hz antes de la entrada al  filtro Tilt Eq
* **Enfoque de los 2 Parámetros por Voz:**  
  * **Param 1 (Morph / PWM):** Ancho de pulso en la onda cuadrada o interpolación continua de triangular a diente de sierra.  
  * **Param 2 (Sub / Detune):** Adición de una sub-octava o un segundo oscilador desafinado internamente para aportar grosor al bajo o pad.  
  * &nbsp;

---

## 4\. Módulos de Procesamiento por Voz

### Filtro Tilt EQ (12 dB/oct) — Diseño "Cut-Only / Sin Boost"

Ecualizador de inclinación de segundo orden basado en **dos shelves simétricos (LF / HF)** que comparten la frecuencia central de pivote (${f}_{c}$). Diseño **exclusivamente de corte, sin realce (boost)**:

* **Rango de corte:** 0 dB a **−24 dB** por shelf.  
* **Control único mediante encoder:** girar a la izquierda baja el shelf LF; girar a la derecha baja el shelf HF; en el centro ambos shelves quedan a 0 dB (plano).  
* **Ventaja de headroom:** al ser cut-only, la ganancia del filtro es siempre $\leq 1.0$ — el EQ no consume presupuesto de headroom (contribución de 0 dB al bus).

### VCA y Envolventes AR — Seguridad Frente al Overshoot de Ataque

* **Estado de la envolvente en Q16.32 (`int32_t`):** el incremento de ataque se acumula en un entero de 32 bits y se **satura explícitamente a 1.0** (`ENV_Q16_ONE`), haciendo imposible el overshoot del último paso de ataque.  
* **Conversión única con clamp:** `env = sat16(env_state >> 16)` — el máximo de la envolvente es exactamente 0x7FFF (1.0 en Q15), nunca 0x8000 (que en int16 se interpretaría como −32768 e invertiría la fase de la señal).  
* **Release exponencial por desplazamiento:** `env_state -= env_state >> k` — decaimiento exponencial bit-exacto sin tablas, sin redondeo y sin estancamiento en valores residuales; terminación explícita en cero (`RELEASE_EPS`).  
* **Aplicación segura:** multiplicación truncante `(osc_out × env) >> 15`, que no puede desbordar (máximo 0x7FFF²). Si se usa redondeo al más próximo (`+0x4000`), se debe clampear el resultado, ya que dos operandos cercanos a 1.0 pueden producir 32768 y desbordar.  
* **Tablas log/exp precalculadas:** la entrada superior debe ser exactamente 0x7FFF, con clamp tras la interpolación.  
* **Ganancia calculada** mediante tabla logarítmica/exponencial precalculada y tiempos de Attack/Release independientes por cada voz.

### LFO con Macro Spread (Phase Offset)

Control global de distribución de fase entre las 4 voces para generar movimiento espacial y evitar picos de volumen simultáneos (Unison, Quad, Pairs, Cascade).

### Pan Law de −3 dB (Potencia Constante)

* Ley de paneo de **−3 dB (potencia constante)**: ganancia 0.7071 (0x5A82 en Q15) por canal en el centro, 1.0 en los extremos.  
* **Presupuesto:** el peor caso por canal de salida es de 4 voces paneadas al mismo extremo (+12 dB), que coincide con el peor caso de la suma de voces y queda cubierto por la compensación fija de −12 dB del mezclador.  
* Vectores de paneo de potencia igual calculados mediante **tablas Q15 precalculadas** (sin llamadas trigonométricas en tiempo de ejecución).

---

## 5\. Control, Secuenciación y Efectos

* **Chord Mapper:** Tablas de asignación fija controladas por notas de entrada (C3 a C5), disparando las 4 voces al unísono en modo latch o mediante micro-crossfades (20–50 ms) para evitar chasquidos. Los crossfades usan ganancias **lineales que suman exactamente 1.0** (no potencia igual, que introduciría \+3 dB ocultos en el punto medio).  
* **Arpegiador y Secuenciador:** Módulos de reproducción rítmica sincronizados al reloj interno o MIDI Clock externo, con modos de disparo (Up, Down, Up\&Down, Order, Random) y una pista de secuencias monofónica por pasos.  
* **Motor FX (Stereo In / Stereo Out):** Efectos basados en tiempo de bajo consumo computacional, incluyendo un algoritmo de reverberación tipo Schroeder/Freeverb y un búfer de delay circular de hasta 750 ms.  
* **Retorno Wet de FX a 0 dB máx:** el retorno de efectos en paralelo puede alcanzar el nivel de la suma directa, contribuyendo hasta **\+6 dB** en el mezclador. El retorno se suma en el bus Q31 y se contabiliza en el presupuesto de headroom (limitador suave maestro antes de la conversión a Q15).  
* **Matriz de Modulación:** Slots fijos por preset que interconectan fuentes (AR Envelope, LFO, Velocity, Channel Pressure, Tilt, Expression) con destinos del motor de audio de forma optimizada en tiempo de ejecución.

---

## 6\. Estrategia de Gain Staging y Headroom

### Presupuesto de Headroom (Peor Caso)

| Elemento | Contribución | Gestión |
| :---- | :---- | :---- |
| Suma de 4 voces a plena escala | \+12 dB | Compensación fija −12 dB (`>>2`) en el mezclador |
| Pan law −3 dB (4 voces al mismo extremo) | \+12 dB | Cubierto por la misma compensación de voces |
| EQ cut-only (máx. −24 dB) | 0 dB | El filtro solo atenúa |
| Retorno wet de FX (0 dB máx, paralelo al dry) | \+6 dB | Bus Q31 \+ limitador suave maestro |
| Env AR clamped a 1.0 | 0 dB | Clamp explícito en Q16.32 |

**Total gestionado: \~18 dB**, cómodamente dentro del bus Q31.

### Reglas de Implementación

1. **Acumulación en 32 bits:** nunca sumar en `int16_t` — el desbordamiento en int16 **se envuelve (wrap)** en lugar de saturar, produciendo distorsión severa. Todos los acumuladores de mezclador y FX en `int32_t`; una única saturación en la salida (`sat16` / `__SSAT`).  
2. **Nivel nominal de mezcla objetivo: \~−12 dBFS**, tratando 0 dBFS como techo de picos.  
3. **Limitador suave maestro (soft clipper cúbico o por tabla, Q15)** como última etapa antes del DAC — red de seguridad, no mecanismo rutinario de ganancia. Si actúa con regularidad, el presupuesto de gain staging está mal y debe corregirse.  
4. **Convetión de escalado uniforme:** todas las interfaces entre módulos en Q15 (`>>15` tras cada multiplicación). Un módulo normalizado a Q14 alimentando a otro en Q15 introduce una ganancia silenciosa ×2.  
5. **Instrumentación por etapa:** pico máximo (valor absoluto) por bloque en cada punto de la cadena (OSC → EQ → VCA → Pan → FX Send → FX Return → Mixer) para identificar la primera etapa que exceda 0.5 de plena escala.

---

*Documento derivado de `especificaciones_tecnicas_chord_occupanther.md` (v1), actualizado con las decisiones de diseño de la sesión del 4 de noviembre de 2026: bus principal Q31, EQ cut-only (−24 dB máx, encoder único), pan law −3 dB, retorno wet de FX a 0 dB máx y corrección del overshoot de ataque de la envolvente AR.*