# Dokumentacja Sterownika Bramy Garażowej ESP32 (BTS7960 + ACS712)

Niniejszy dokument opisuje architekturę kodu, logikę działania oraz konfigurację sprzętową i programową sterownika bramy garażowej opartego na mikrokontrolerze **ESP32**, silniku prądu stałego (DC), dedykowanym mostku H **BTS7960** oraz czujniku prądu **ACS712-20A**.

---

## 1. Konfiguracja Sprzętowa (Pinout)

Wszystkie przypisania pinów oraz domyślne parametry są zdefiniowane w pliku nagłówkowym [config.h](file:///c:/Users/mikek/Documents/Projekty/GarageDoorController/src/config.h).

| Pin ESP32 | Nazwa w kodzie | Rola / Połączenie | Uwagi |
| :--- | :--- | :--- | :--- |
| **GPIO 26** | `MOTOR_R_PWM` | Sygnał PWM dla prawego kierunku mostka BTS7960 | Przewód pomarańczowy |
| **GPIO 27** | `MOTOR_L_PWM` | Sygnał PWM dla lewego kierunku mostka BTS7960 | Przewód żółty |
| **GPIO 25** | `MOTOR_R_EN` | Sygnał Enable (włączenie) dla prawej strony mostka | Przewód czerwony |
| **GPIO 33** | `MOTOR_L_EN` | Sygnał Enable (włączenie) dla lewej strony mostka | Przewód brązowy |
| **GPIO 16** | `PIN_LIMIT_OPEN` | Wejście krańcówki górnej (Brama otwarta) | Aktywne LOW (PULLUP) |
| **GPIO 13** | `PIN_LIMIT_CLOSE`| Wejście krańcówki dolnej (Brama zamknięta) | Aktywne LOW (PULLUP) |
| **GPIO 19** | `PIN_WALL_BUTTON`| Fizyczny dzwonkowy przycisk ścienny | Aktywne LOW (PULLUP) |
| **GPIO 18** | `PIN_SAFETY_SENSOR`| Bariera podczerwieni (Fotokomórka NC) | Stan LOW = linia przerwana |
| **GPIO 32** | `PIN_RX` | Odbiornik radiowy RF 433 MHz | Standardowy moduł odbiorczy |
| **GPIO 34** | `PIN_ACS712` | Analogowe wejście pomiaru prądu silnika | Przewód pomarańczowy |

---

## 2. Pętla Maszyny Stanów (State Machine)

Ruch bramy jest kontrolowany przez maszynę stanów zdefiniowaną w pliku [DoorController.h](file:///c:/Users/mikek/Documents/Projekty/GarageDoorController/src/DoorController.h):

* `DOOR_IDLE` – Stan bezczynności (początkowy).
* `DOOR_OPENING` – Brama otwiera się.
* `DOOR_CLOSING` – Brama zamyka się.
* `DOOR_OPEN` – Brama w pełni otwarta (krańcówka góra wciśnięta).
* `DOOR_CLOSED` – Brama w pełni zamknięta (krańcówka dół wciśnięta).
* `DOOR_STOPPED_MIDWAY` – Brama zatrzymana ręcznie w połowie drogi.
* Stany kalibracji: `DOOR_LEARNING_START`, `DOOR_LEARNING_OPENING`, `DOOR_LEARNING_CLOSING`, `DOOR_LEARNING_REOPENING`.

---

## 3. Szczegółowa Logika Działania Przycisków

### A. Przycisk Krokowy (`toggle` / Przycisk ścienny / Pilot przycisk Krok)
Przycisk krokowy zawsze dba o zmianę kierunku ruchu w logiczny sposób:
* **Gdy brama jedzie** (otwiera się lub zamyka): Jedno naciśnięcie natychmiast zatrzymuje bramę (przejście do stanu `DOOR_STOPPED_MIDWAY`). Zapamiętywany jest ostatni kierunek ruchu.
* **Gdy brama stoi w połowie drogi**: Kolejne naciśnięcie wznawia jazdę w **przeciwną stronę** niż ta, w którą brama poruszała się przed zatrzymaniem.
* **Gdy brama stoi na krańcówce** (jest w pełni otwarta lub zamknięta): Naciśnięcie od razu uruchamia ruch w wolną stronę (bez wchodzenia w stan STOP).

### B. Dedykowany Przycisk STOP (Pilot / Web UI)
Dedykowany przycisk wyłączenia ma specyficzne, bezpieczne zachowanie:
* **W trakcie jazdy**: Zatrzymuje pracę silnika na żądanie.
* **Gdy brama już stoi**: Kolejne wciśnięcie przycisku STOP **zawsze uruchamia ruch do góry (otwieranie)**. Zapobiega to przypadkowemu zamknięciu bramy (np. na przeszkodę) po awaryjnym stopie.

### C. Opóźnienie Ochronne Silnika (Motor Protection Delay)
Przy gwałtownej zmianie kierunku (np. z otwierania bezpośrednio na zamykanie w panelu Web), sterownik:
1. Zatrzymuje silnik wywołaniem `commandStop()`.
2. Wprowadza **500 ms opóźnienia ochronnego** (`delay(500)`).
3. Dopiero po tym czasie włącza mostek H w przeciwnym kierunku.
*Zapobiega to powstawaniu niszczycielskich prądów zwarciowych i udarów mechanicznych na przekładni silnika.*

---

## 4. Śledzenie Pozycji w Czasie Rzeczywistym

Pozycja bramy jest stale estymowana w locie za pomocą zmiennej `_positionPercent` ($0.0\% - 100.0\%$):

1. **Obliczanie w locie:** Co każdy cykl głównej pętli `update()` sterownik mierzy czas Delta $dt$ (w milisekundach). Na podstawie średnich czasów otwierania i zamykania (`_avgOpenTimeMs`, `_avgCloseTimeMs`) pozycja jest odpowiednio korygowana:
   * **Przy otwieraniu:** $\text{Pozycja} \mathrel{+}= \frac{dt}{\text{avgOpenTimeMs}} \times 100\%$
   * **Przy zamykaniu:** $\text{Pozycja} \mathrel{-}= \frac{dt}{\text{avgCloseTimeMs}} \times 100\%$
2. **Korekta na krańcówkach:** Po najechaniu na fizyczny styk krańcowy, pozycja jest natychmiastowo wyrównywana do twardych wartości: `0.0f` dla dołu i `100.0f` dla góry.
3. **Pamięć NVS:** Przy każdym wyłączeniu silnika aktualny procent otwarcia jest zapisywany w pamięci nieulotnej ESP32 (Flash). Przy włączeniu zasilania pozycja jest wczytywana z NVS, a stany krańcówek weryfikują jej poprawność.
4. **Zwalnianie silnika (Soft Start/Stop):** 
   Na podstawie zmiennej pozycji wyznaczane są strefy spowolnienia. Silnik zwalnia do **30% mocy** (`SLOW_SPEED_PERCENT`), gdy pozycja bramy wynosi:
   * **$\le 15\%$** (blisko ziemi)
   * **$\ge 85\%$** (blisko sufitu)
   W strefie środkowej ($16\% - 84\%$) silnik zawsze pracuje z prędkością **100%**. Dzięki temu start bramy z połowy drogi odbywa się od razu z pełną prędkością, a spowolnienie następuje tylko przed końcem trasy.

---

## 5. Zabezpieczenie Przeciążeniowe (Amperometryka)

Sterownik nie posiada fizycznego dzielnika napięcia na wejściu analogowym. Napięcie $2.5\text{V}$ (stan jałowy czujnika zasilanego z 5V przy braku prądu) spada w kierunku $0\text{V}$ podczas pracy silnika. 
* Czułość czujnika wynosi nominalnie **$100\text{ mV/A}$** ($1\text{ mV} = 10\text{ mA}$).
* Mnożnik przeliczenia w [CurrentSensor.cpp](file:///c:/Users/mikek/Documents/Projekty/GarageDoorController/src/CurrentSensor.cpp) to dokładnie `10.0f` (`ACS712_MILLIAMPS_PER_MV`).

### Profilowanie prądowe (Samouczenie)
1. W trybie samouczenia (`startLearning`), brama wykonuje 3 pełne cykle góra-dół, próbkując prąd silnika co 100 ms.
2. Zmierzone prądy są uśredniane i mapowane na profil składający się z **50 segmentów** drogi bramy (zapisywanych w pamięci NVS).
3. Podczas normalnej pracy funkcja `checkOvercurrent()` odczytuje aktualną pozycję procentową bramy, wyznacza odpowiedni segment ($0 - 49$) i porównuje pobierany prąd z zapisanym prądem bazowym:
   $$\text{Maksymalny Prąd} = \text{Prąd bazowy segmentu} + \text{Margines przeciążenia (Delta I)}$$
4. Jeśli prąd przekroczy limit (domyślnie o $1500\text{ mA}$ ponad normę), następuje awaryjne zatrzymanie silnika (lub auto-rewers). Ignorowany jest jedynie prąd rozruchowy silnika w pierwszych $500\text{ ms}$ ruchu.

---

## 6. Bezpieczeństwo i Autonomiczność (Fail-safe)

1. **Bariera bezpieczeństwa (Fotokomórka NC):**
   * Fotokomórka działa w pętli Normally Closed (zwarta do masy w stanie bezpiecznym). Rozwarcie pętli (stan LOW na pinie) podczas zamykania bramy natychmiast wyłącza silnik, odczekuje 300 ms i uruchamia pełny **automatyczny rewers bezpieczeństwa** (otwieranie do samej góry).
2. **Watchdog systemowy:**
   * ESP32 posiada wbudowany **Task Watchdog Timer (TWDT)** ustawiony na **5 sekund**. Jeśli pętla główna programu zawiesi się (np. z powodu błędu WiFi), watchdog zrestartuje mikrokontroler, co natychmiast przywróci piny wyjściowe do stanu wejściowego (wyłączając silnik i mostek H).
3. **Zabezpieczenie fizyczne (Elektryczne):**
   * Najważniejszym zabezpieczeniem przed zawieszeniem układu jest fizyczny wyłącznik (np. kołyskowy przycisk bezpieczeństwa E-STOP) wpięty **szeregowo w linię zasilania Enable (EN)** mostka BTS7960. Rozwarcie tego przełącznika fizycznie odcina zasilanie sterowania tranzystorów mostka H i natychmiast zatrzymuje silnik, niezależnie od stanu programu ESP32.

---

## 7. Panel Web i Monitoring WiFi

Panel sieciowy udostępnia responsywny interfejs HTML/CSS/JS obsługiwany w dwóch trybach:
* **Tryb normalny:** Pełne sterowanie bramą (OTWÓRZ / STOP / ZAMKNIJ), podgląd wykresu prądu ostatniego przejazdu na tle profilu bezpieczeństwa, historia logów systemowych (max 20 wpisów, oczyszczona z szumów radiowych).
* **Tryb konfiguracji (Hotspot AP):** Uruchamiany przyciskiem fizycznym BOOT na ESP32 lub ze strony WWW. Umożliwia parowanie pilotów 433 MHz (sekwencyjne uczenie przycisków), zmianę czułości przeciążenia (Delta I), odwrócenie obrotów silnika (invert) oraz kalibrację prądu jałowego czujnika.

### Wskaźnik siły sygnału WiFi
W trybie normalnym, pod plakietką statusu, wyświetlany jest dynamiczny wskaźnik sieci domowej:
* Wyświetla aktualną nazwę sieci (SSID) oraz poziom sygnału w dBm (np. `📶 Dom_WiFi (-65 dBm)`).
* Posiada kolorową diodę sygnalizującą jakość sygnału:
  * **Zielona** ($\ge -50\text{ dBm}$) – sygnał doskonały.
  * **Jasnozielona** ($-60$ do $-51\text{ dBm}$) – bardzo dobry.
  * **Niebieska** ($-70$ do $-61\text{ dBm}$) – dobry.
  * **Żółta** ($-80$ do $-71\text{ dBm}$) – słaby.
  * **Czerwona** ($< -80\text{ dBm}$) – bardzo słaby (zagrożenie zerwaniem połączenia).
* W trybie Hotspotu wyświetla pomarańczową informację o własnej sieci: `AP: Brama_Konfiguracja`.
