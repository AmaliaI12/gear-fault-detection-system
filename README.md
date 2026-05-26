# Sistem de Detectie Piese Defecte
**Platforma:** ATmega (AVR), 16 MHz  
**Limbaj:** C (avr-gcc)  
**Autor:** Ionescu Amalia   
**Versiune:** 1.0

---

## Cuprins

1. [Descrierea generala a sistemului](#1-descrierea-generala-a-sistemului)
2. [Arhitectura hardware](#2-arhitectura-hardware)
3. [Constante si variabile globale](#3-constante-si-variabile-globale)
4. [Modul ADC](#4-modul-adc)
5. [Ceasul software (Timer1)](#5-ceasul-software-timer1)
6. [Motorul DC (Timer2 / PWM)](#6-motorul-dc-timer2--pwm)
7. [Comunicatia I2C / TWI](#7-comunicatia-i2c--twi)
8. [Display-ul LCD](#8-display-ul-lcd)
9. [Comunicatia seriala USART](#9-comunicatia-seriala-usart)
10. [Hardware general — LED, buzzer, buton](#10-hardware-general--led-buzzer-buton)
11. [Comunicatia SPI](#11-comunicatia-spi)
12. [Cardul SD — comenzi de nivel jos](#12-cardul-sd--comenzi-de-nivel-jos)
13. [Sistemul de logging pe SD](#13-sistemul-de-logging-pe-sd)
14. [Alarma](#14-alarma)
15. [Detectorul de piese defecte](#15-detectorul-de-piese-defecte)
16. [Functia principala `main`](#16-functia-principala-main)
17. [Fluxul complet al unui ciclu](#17-fluxul-complet-al-unui-ciclu)

---

## 1. Descrierea generala a sistemului

Sistemul realizeaza **inspectia automata a pieselor pe o banda de productie**. O piesa (de exemplu un rotor dintat) este rotita de un motor DC in fata unui senzor analogic. Senzorul genereaza un semnal periodic — cate un impuls pentru fiecare dinte al piesei. Daca un dinte lipseste, semnalul cade sub un prag, iar sistemul clasifica piesa drept **defecta**.

**Ciclul de functionare:**

```
Citire prag → Pornire motor → Scanare (250 esantioane) → Clasificare
     ↓               ↓                ↓                       ↓
  ADC canal 0    Timer PWM        ADC canal 0          OK / DEFECT
```

La detectarea unui defect:
- Se opreste motorul
- Se activeaza alarma (LED rosu + buzzer)
- Se salveaza un log pe cardul SD cu timestamp si statistici
- Operatorul reseteaza manual prin apasarea butonului

La fiecare **lot de 5 piese**, sistemul afiseaza pe serial istoricul complet al defectelor.

---

## 2. Arhitectura hardware

| Periferic         | Pin(i)              | Rol                                      |
|-------------------|---------------------|------------------------------------------|
| ADC canal 0       | ADC0                | Senzor inductiv / optic                  |
| Timer1 (CTC)      | intern              | Ceas software — tick de 1 secunda        |
| Timer2 (Fast PWM) | OC2A / PB4          | Control viteza motor DC                  |
| Motor — directie  | PA0, PA1            | Directia de rotatie (punte H)            |
| TWI / I2C         | SDA, SCL            | Comunicatie cu display LCD               |
| LCD 16×2          | I2C, adresa 0x27    | Afisaj statistici si mesaje              |
| USART0            | TX0                 | Debug serial la 9600 baud                |
| LED verde         | PC7                 | Stare normala (sistem activ)             |
| LED rosu          | PC6                 | Stare de alarma (piesa defecta)          |
| Buzzer            | PH6                 | Semnal sonor alarma                      |
| Buton reset       | PE4 (INT4)          | Oprire manuala alarma                    |
| SPI               | PB0 (CS), PB1 (SCK), PB2 (MOSI), PB3 (MISO) | Comunicatie card SD |
| Card SD           | SPI                 | Logging persistent al defectelor         |

---

## 3. Constante si variabile globale

### Constante de configurare

```c
#define VITEZA_MOTOR        45
#define INCALZIRE_MOTOR_MS  500
#define MARIME_LOT          5
```

- **`VITEZA_MOTOR`** — valoarea registrului OCR2A pentru PWM, pe scara 0–255. Valoarea 45 corespunde unui duty cycle de ~18%, suficient pentru rotatie lenta si controlata.
- **`INCALZIRE_MOTOR_MS`** — timpul de asteptare dupa pornirea motorului, inainte de a incepe scanarea. Permite stabilizarea mecanica a benzii.
- **`MARIME_LOT`** — numarul de piese dupa care se afiseaza un raport intermediar pe portul serial.

### Constante pentru formatul log-ului SD

```c
#define SD_MAGIC            0xDEAD
#define SECTOR_ANTET        0UL
#define SECTOR_DATE         1UL
#define MARIME_INTRARE      8
#define INTRARI_PE_SECTOR   64
```

- **`SD_MAGIC`** — valoare de verificare (magic number). Daca sectorul de antet nu contine aceasta valoare, log-ul este considerat nou sau corupt si se reseteaza.
- **`SECTOR_ANTET`** — sectorul 0 al cardului SD stocheaza metadatele log-ului (magic + numarul de intrari).
- **`SECTOR_DATE`** — de la sectorul 1 incolo se stocheaza intrarile propriu-zise.
- **`MARIME_INTRARE`** — fiecare intrare ocupa 8 bytes: ora, minutul, secunda, total piese (2B), total defecte (2B), marker de validitate.
- **`INTRARI_PE_SECTOR`** — 512 bytes / 8 bytes = 64 de intrari per sector de 512 bytes.

### Variabile volatile (modificate din ISR)

```c
volatile uint8_t  secunda_curenta, minut_curent, ora_curenta;
volatile uint16_t piese_total, piese_defecte;
volatile uint8_t  alarma_activa;
```

Toate sunt declarate `volatile` deoarece sunt scrise din rutine de intrerupere si citite din codul principal. Fara `volatile`, compilatorul ar putea elimina citirile, considerandu-le redundante — ceea ce ar produce comportament nedefinit.

---

## 4. Modul ADC

### `void ADC_init(void)`

Initializeaza convertorul analog-digital al microcontrolerului.

- **Referinta de tensiune:** `REFS0 = 1` → referinta externa AVcc (tensiunea de alimentare, ~5V). Toate citirile vor fi raportate fata de aceasta.
- **Prescaler:** `/128` → frecventa ADC = 16MHz / 128 = 125 kHz. ADC-ul AVR functioneaza optim intre 50 kHz si 200 kHz, deci aceasta este o valoare conservatoare care maximizeaza precizia.

### `uint16_t ADC_citeste(uint8_t canal)`

Citeste o valoare de la canalul ADC specificat si returneaza rezultatul pe 10 biti (0–1023).

- Selecteaza canalul dorit prin modificarea campului MUX din registrul ADMUX, fara a afecta bitul de referinta deja setat.
- Porneste o conversie prin setarea bitului `ADSC`.
- **Blocheaza** executia (busy-wait) pana la finalizarea conversiei — `ADSC` revine automat la 0.
- Returneaza valoarea din registrul `ADC` (16 biti, dar semnificativi sunt doar 10).

> **Nota:** Functia este blocanta (~104 µs la 125 kHz). Acest lucru este acceptabil in contextul aplicatiei, deoarece buclele de scanare au deja un delay de 2 ms per esantion.

---

## 5. Ceasul software (Timer1)

### `void ceas_software_init(void)`

Configureaza Timer1 in modul **CTC (Clear Timer on Compare)** pentru a genera o intrerupere exacta la fiecare secunda.

- **Prescaler /1024:** 16 MHz / 1024 = 15.625 Hz perioada de baza.
- **OCR1A = 15624:** timer-ul numara de la 0 la 15624 si se reseteaza → 15625 pasi × (1/15625 Hz) = **1 secunda exact**.
- Activeaza intreruperea de comparare (`OCIE1A`).

### `ISR(TIMER1_COMPA_vect)`

Rutina de intrerupere apelata automat la fiecare secunda.

Implementeaza un ceas software cu structura clasica de contoare imbricate:

```
secunda → 0..59 → la overflow: incrementeaza minut
minut   → 0..59 → la overflow: incrementeaza ora
ora     → 0..23 → la overflow: reset la 0
```

Ceasul porneste de la valoarea setata in `main` (implicit 08:30:00) si nu are sincronizare cu un RTC extern.

---

## 6. Motorul DC (Timer2 / PWM)

### `void motor_init(void)`

Pregateste Timer2 si pinii de control pentru motorul DC.

- Configureaza **PB4 (OC2A)** ca iesire PWM.
- Configureaza **PA0 si PA1** ca iesiri de directie (pentru o punte H).
- Modul **Fast PWM, non-inverting** — duty cycle proportional cu OCR2A.
- Prescaler `/64` → frecventa PWM = 16MHz / 64 / 256 = ~977 Hz. Suficient pentru controlul unui motor DC fara zgomot audibil semnificativ.
- Pornire cu OCR2A = 0 si directie neutra (PA0 = PA1 = 0).

### `void motor_porneste(uint8_t viteza)`

Porneste motorul cu o secventa de soft-start pentru a evita curentii de varf la pornire.

1. Seteaza directia **inainte** (PA0 = 1, PA1 = 0).
2. Aplica un duty cycle mare (OCR2A = 150 ≈ 59%) timp de 100 ms pentru a depasi inertia statica.
3. Reduce duty cycle la valoarea de lucru (`viteza`, implicit 45 ≈ 18%).

> **De ce soft-start?** La pornire, un motor oprit are rezistenta mecanica mare. Un duty cycle mic poate sa nu fie suficient pentru a porni rotatia. Impulsul initial de 100 ms asigura pornirea, iar reducerea ulterioara mentine rotatia la viteza controlata.

### `void motor_opreste(void)`

Opreste imediat motorul prin anularea semnalului de directie si setarea PWM la 0. Nu implementeaza franare activa.

---

## 7. Comunicatia I2C / TWI

Functiile TWI implementeaza protocolul I2C la nivel de biti, folosit exclusiv pentru comunicarea cu display-ul LCD prin adaptorul PCF8574.

### `void TWI_init(void)`

Initializeaza modulul TWI al microcontrolerului.

- **TWBR = 72** → frecventa SCL = 16MHz / (16 + 2×72×1) ≈ **100 kHz** (modul standard I2C).
- Activeaza modulul TWI prin `TWEN`.

### `static void TWI_start(void)`

Genereaza **conditia START** pe magistrala I2C (SDA coboara in timp ce SCL este ridicat). Foloseste un timeout de 40000 de iteratii pentru a evita blocarea in caz de eroare de magistrala.

### `static void TWI_stop(void)`

Genereaza **conditia STOP** (SDA urca in timp ce SCL este ridicat), eliberand magistrala.

### `static void TWI_scrie(uint8_t data)`

Trimite un byte pe magistrala si asteapta confirmarea transmisiei (`TWINT`). Nu verifica ACK/NACK — daca dispozitivul nu raspunde, functia returneaza oricum dupa timeout.

---

## 8. Display-ul LCD

Display-ul este un modul LCD 16×2 caractere, conectat prin adaptorul I2C **PCF8574** (expandor de porturi), la adresa **0x27**. Comunicarea se face in **mod 4 biti** (nibble mode).

### `static void LCD_scrie_nibble(uint8_t nibble, uint8_t rs)`

Trimite jumatate din byte (4 biti) la LCD printr-o singura tranzactie I2C.

- **rs = 0** → comanda; **rs = 1** → caracter de afisat.
- Bitul 3 (BL) este mereu setat → backlight-ul ramane permanent aprins.
- Genereaza puls pe pinul **EN** (bitul 2): ridicat → pauza 1µs → coborat → pauza 50µs. LCD-ul citeste datele pe frontul coborator al EN.

### `static void LCD_trimite(uint8_t valoare, uint8_t rs)`

Trimite un byte complet la LCD in doua apeluri `LCD_scrie_nibble`:
1. Nibble superior (bitii 7–4)
2. Nibble inferior (bitii 3–0, shiftat la stanga cu 4)

### `void LCD_init(void)`

Secventa de initializare conform datasheet-ului Hitachi HD44780:

1. Pauza de 50 ms dupa alimentare (stabilizare tensiune).
2. Trei comenzi `0x30` (mod 8 biti) cu pauze specifice — reset hardware.
3. Comanda `0x20` — comutare in **mod 4 biti**.
4. `0x28` — 2 linii, font 5×8 pixeli.
5. `0x0C` — display pornit, cursor ascuns.
6. `0x06` — cursor se muta la dreapta dupa fiecare caracter.
7. `0x01` — stergere ecran (necesita 2 ms).

### `static void LCD_pozitie(uint8_t linie, uint8_t coloana)`

Muta cursorul la pozitia specificata. LCD-ul are un singur spatiu de adrese, cu linia 0 incepand la adresa `0x80` si linia 1 la `0xC0`.

### `static void LCD_print(const char *sir)`

Afiseaza un sir de caractere C, caracter cu caracter, de la pozitia curenta a cursorului.

### `static void LCD_print_numar(uint16_t numar)`

Afiseaza un numar intreg fara semn pe LCD, fara a folosi `printf` sau `sprintf` (care ar adauga ~1.5KB la dimensiunea binarului pe AVR).

Algoritmul extrage cifrele de la dreapta la stanga, le stocheaza intr-un buffer local, apoi le afiseaza in ordine inversa.

### `void LCD_afiseaza_statistici(void)`

Compune si afiseaza un ecran standard cu statisticile curente:
```
Piese bune: XXX
Defecte:    YYY
```

### `void LCD_afiseaza_mesaj(const char *linia1, const char *linia2)`

Afiseaza un mesaj liber pe una sau doua linii. Daca `linia2` este `NULL`, a doua linie ramane nemodificata. Folosit pentru mesaje de stare: `"PIESA OK"`, `"PIESA DEFECTA!"`, etc.

---

## 9. Comunicatia seriala USART

### `void USART_init(uint32_t baud)`

Configureaza USART0 pentru transmisie seriala asincrona.

- Calculeaza automat registrul UBRR din formula: `UBRR = F_CPU / 16 / baud - 1`.
- La 9600 baud si 16 MHz → UBRR = 103 → eroare < 0.1%.
- Format: **8 biti date, 1 bit stop, fara paritate** (8N1 — standard universal).
- Activeaza **doar transmisia** (`TXEN0`) — nu avem nevoie de receptie.

### `static int USART_putchar(char c, FILE *stream)`

Functie de nivel jos integrata cu sistemul de stream-uri din avr-libc. Permite utilizarea `printf` standard pentru debug serial.

- La caracterul `'\n'` (newline), trimite automat si `'\r'` (carriage return) pentru compatibilitate cu terminalele seriale.
- Blocheaza executia pana cand registrul de transmisie este liber (`UDRE0`).

### `FILE iesire_uart`

Stream-ul creat cu `FDEV_SETUP_STREAM` care leaga `printf` de functia `USART_putchar`. Atribuirea `stdout = &iesire_uart` in `main` redirectioneaza toate apelurile `printf` spre portul serial.

---

## 10. Hardware general — LED, buzzer, buton

### `void hardware_init(void)`

Configureaza pinii de intrare/iesire pentru indicatorii vizuali si sonori.

| Pin  | Directie | Rol                        |
|------|----------|----------------------------|
| PC7  | Iesire   | LED verde — sistem activ   |
| PC6  | Iesire   | LED rosu — alarma          |
| PH6  | Iesire   | Buzzer activ               |
| PE4  | Intrare  | Buton reset (pull-up intern)|

- Butonul foloseste **pull-up intern** (`PORTE |= (1 << PE4)`). Starea inactiva este `HIGH`; apasarea conecteaza la GND → flanc coborator.
- `INT4` este configurat pe **flanc coborator** (`ISC41=1, ISC40=0`).
- Starea initiala: LED verde aprins, LED rosu stins, buzzer stins.

### `ISR(INT4_vect)`

Rutina de intrerupere externa declansata la apasarea butonului de reset.

Seteaza `alarma_activa = 0`, ceea ce provoaca iesirea din bucla de asteptare din `alarma_porneste()`. Este singura modalitate de a opri alarma — sistemul nu se reseteaza automat.

---

## 11. Comunicatia SPI

### `void SPI_init(void)`

Configureaza modulul SPI in **modul master** pentru comunicarea cu cardul SD.

| Pin  | Rol   |
|------|-------|
| PB0  | CS (Chip Select) — activ LOW |
| PB1  | SCK (clock)     |
| PB2  | MOSI (date iesire) |
| PB3  | MISO (date intrare) |

- **Modul 0** (CPOL=0, CPHA=0) — compatibil cu cardul SD in modul SPI.
- **Prescaler /128** la initializare (125 kHz) — conservator, conform cerintelor de initializare SD. Ulterior, dupa initializarea cardului, viteza este crescuta la **F_CPU/2 = 8 MHz**.

### `static inline uint8_t SPI_transfer(uint8_t data)`

Trimite un byte pe MOSI si primeste simultan un byte pe MISO (SPI este full-duplex). Blocheaza pana la finalizarea transferului (`SPIF`).

---

## 12. Cardul SD — comenzi de nivel jos

### Functiile `SD_selecteaza()` si `SD_deselecteaza()`

Controleaza pinul CS (Chip Select). Cardul SD asculta pe SPI **doar cand CS este LOW**. `SD_deselecteaza()` trimite si un byte dummy (`0xFF`) pentru a finaliza corect tranzactia curenta si a lasa magistrala intr-o stare stabila.

### `static uint8_t SD_comanda(uint8_t cmd, uint32_t arg, uint8_t crc)`

Trimite o comanda SD in format standard si returneaza primul byte de raspuns R1.

Structura unui frame de comanda SD (6 bytes):
```
[01|cmd(6)] [arg(31:24)] [arg(23:16)] [arg(15:8)] [arg(7:0)] [crc(7)|1]
```

Raspunsul R1 este asteptat pana la 10 bytes dupa comanda (cardul poate insera bytes `0xFF` de umplutura). Primul byte cu bitul 7 = 0 este considerat raspuns valid.

> **Cardul ramane selectat** dupa aceasta functie. Deselectarea este responsabilitatea apelantului.

### `uint8_t SD_citesteBloc(uint32_t sector, uint8_t *buf)`

Citeste un bloc de 512 bytes din sectorul specificat in bufferul `buf`.

Protocolul de citire SD:
1. Trimite **CMD17** (READ_SINGLE_BLOCK) cu adresa sectorului ca argument.
2. Verifica raspunsul R1 (trebuie sa fie `0x00`).
3. Asteapta **token-ul de date `0xFE`** — cardul il trimite cand datele sunt gata (timeout ~500 ms).
4. Citeste cei 512 bytes de date.
5. Citeste 2 bytes de CRC (ignorati).

### `uint8_t SD_scrieBloc(uint32_t sector, const uint8_t *buf)`

Scrie un bloc de 512 bytes in sectorul specificat.

Protocolul de scriere SD:
1. Trimite **CMD24** (WRITE_BLOCK).
2. Verifica raspunsul R1.
3. Trimite un byte idle, apoi **token-ul de date `0xFE`**.
4. Trimite cei 512 bytes.
5. Trimite 2 bytes CRC dummy.
6. Citeste **raspunsul de date** — bitii 4:0 trebuie sa fie `0x05` (Data Accepted).
7. Blocheaza pana cand cardul finalizeaza scrierea fizica (DO = HIGH).

### `uint8_t SD_init(void)`

Secventa completa de initializare a cardului SD in modul SPI, in conformitate cu specificatia SD v2.0.

**Pasii de initializare:**

| Pas    | Comanda | Scop                                              | Raspuns asteptat |
|--------|---------|---------------------------------------------------|------------------|
| Wake-up| —       | ≥74 pulsuri de clock cu CS ridicat                | —                |
| Reset  | CMD0    | Trece cardul in modul SPI                         | `0x01` (idle)    |
| Verificare tensiune | CMD8 | Confirma compatibilitatea cu 3.3V / 5V si protocolul v2 | `0x01` + echo `0x01AA` |
| Initializare | ACMD41 | Porneste procesul intern de initializare (HCS=1 pentru SDHC) | `0x00` |
| Tip card | CMD58 | Citeste OCR — confirma daca e SDHC sau SDSC      | `0x00`           |

La finalul initializarii, viteza SPI este crescuta de la 125 kHz la **8 MHz**.

---

## 13. Sistemul de logging pe SD

Log-ul este stocat in format binar raw, fara filesystem. Structura pe disk:

```
Sector 0 (SECTOR_ANTET):
  [0x00-0x01] Magic number: 0xDEAD
  [0x02-0x03] Numar intrari: uint16_t
  [0x04-0x1FF] Rezervat

Sector 1+ (SECTOR_DATE):
  Per intrare (8 bytes):
  [+0] Ora      : uint8_t
  [+1] Minutul  : uint8_t
  [+2] Secunda  : uint8_t
  [+3-+4] Piese total   : uint16_t big-endian
  [+5-+6] Piese defecte : uint16_t big-endian
  [+7] Marker validitate: 0xAA
```

### `void SD_log_init(void)`

Citeste sectorul de antet si verifica magic number-ul. Daca magic-ul este corect, recupereaza numarul de intrari existente (log persistent intre reporniri). Daca nu, reseteaza contorul la 0 (log nou).

### `void SD_scrie_log(uint8_t ora, uint8_t minut, uint8_t secunda)`

Salveaza o noua intrare de log folosind strategia **read-modify-write**:

1. Calculeaza sectorul si offset-ul in sector pentru intrarea curenta.
2. Citeste sectorul intreg in `bloc_sd`.
3. Modifica cei 8 bytes corespunzatori.
4. Rescrie intregul sector (SD-ul nu suporta scriere partiala de bloc).
5. Incrementeaza `numar_intrari_log`.
6. Actualizeaza sectorul de antet cu noul contor.

> **De ce read-modify-write?** Cardul SD poate fi scris **doar in blocuri de 512 bytes**. Nu exista operatie de scriere partiala. Prin urmare, pentru a modifica 8 bytes, trebuie sa citim intregul sector, sa modificam local, si sa rescriem tot.

### `void SD_afiseaza_istoric(void)`

Parcurge toate sectoarele de date si afiseaza pe UART fiecare intrare valida (marcata cu `0xAA`). Intrarile fara marker sunt considerate corupte si sunt sarite.

---

## 14. Alarma

### `static void alarma_porneste(void)`

Activeaza alarma sonora si vizuala si **blocheaza executia** pana la interventia operatorului.

Secventa:
1. Stinge LED-ul verde (PC7), aprinde LED-ul rosu (PC6).
2. Seteaza `alarma_activa = 1`.
3. Intra intr-o bucla infinita care **toggle-uieste buzzer-ul** la fiecare 500 µs → ton de ~1 kHz.
4. Bucla se termina doar cand ISR-ul INT4 (butonul) reseteaza `alarma_activa` la 0.
5. Revine la starea normala: LED verde aprins, LED rosu stins.

> **Atentie la concurenta de date:** `alarma_activa` este scrisa din ISR si citita din main. Deoarece este un `uint8_t` (operatie atomica pe AVR 8-bit), nu este necesara protectie suplimentara cu `cli/sei`.

---

## 15. Detectorul de piese defecte

### `static uint8_t citiri_consecutive_gol`

Contor persistent care urmareste cate esantioane consecutive au cazut sub pragul ADC. Resetat explicit la 0 la inceputul fiecarei scanari noi.

### `uint8_t detector_update(uint16_t valoare_adc)`

Analizeaza un singur esantion ADC si returneaza `1` daca piesa este defecta, `0` altfel.

**Logica de decizie:**

```
daca valoare_adc > prag_adc:
    → material detectat → reseteaza contorul → returneaza 0 (OK)
altfel:
    → gol posibil → incrementeaza contorul
    daca contor > 4 (5 citiri consecutive sub prag):
        → GOL CONFIRMAT → returneaza 1 (DEFECT)
    altfel:
        → zgomot tranzitoriu → returneaza 0
```

**De ce 5 citiri consecutive?** Filtrul de histerezis evita alarmele false cauzate de zgomotul electromagnetic sau vibratii mecanice. Un singur esantion sub prag nu este concludent; cinci esantioane consecutive la 2 ms/esantion confirma un gol de minim 10 ms — suficient pentru a diferentia un dinte lipsa de zgomot.

**Calibrarea pragului:** Valoarea `prag_adc` este citita la inceputul fiecarui ciclu, **inainte** de montarea piesei. Astfel, pragul reflecta nivelul de zgomot de fond al senzorului in conditii reale. Aceasta abordare compenseaza automat variatiile de iluminare, temperatura sau uzura a senzorului.

---

## 16. Functia principala `main`

`main` orchestreaza toate modulele si implementeaza bucla principala de procesare.

### Secventa de initializare

```c
USART_init(9600);          // serial debug
TWI_init();                // I2C pentru LCD
LCD_init();                // display
hardware_init();           // LED, buzzer, buton, INT4
motor_init();              // PWM motor
ADC_init();                // senzor
ceas_software_init();      // Timer1
sei();                     // activam intreruperile globale
SD_init() + SD_log_init(); // card SD
```

### Bucla principala (`while(1)`)

Fiecare iteratie a buclei corespunde procesarii **unei singure piese**:

```
1. Citire prag ADC (senzor fara piesa)
2. Pornire motor + asteptare stabilizare (500 ms)
3. Scanare: 250 esantioane × 2 ms = 500 ms de analiza
4. Oprire motor
5. Decizie: OK sau DEFECT
6. Actualizare statistici + LCD
7. La fiecare MARIME_LOT piese: raport pe serial
```

---

## 17. Fluxul complet al unui ciclu

```
┌─────────────────────────────────────────────────┐
│              INCEPUT CICLU NOUA PIESA           │
└───────────────────────┬─────────────────────────┘
                        │
                        ▼
            Citire prag_adc = ADC(canal 0)
            (senzor in aer liber — valoare de referinta)
                        │
                        ▼
            motor_porneste(VITEZA_MOTOR)
            _delay_ms(500) — stabilizare mecanica
                        │
                        ▼
              ┌─────────────────┐
              │  Bucla scanare  │ 250 iteratii × 2ms
              │  valoare = ADC  │
              │  detector_update│
              └────────┬────────┘
                       │
              dinte_lipsa = 0/1
                       │
           ┌───────────┴────────────┐
           │ DEFECT                 │ OK
           ▼                        ▼
    piese_defecte++           motor_opreste()
    LCD: "PIESA DEFECTA"      LCD: "PIESA OK"
    SD_scrie_log()            _delay_ms(3000)
    motor_opreste()                 │
    alarma_porneste()               │
    (asteapta buton)                │
    LCD: "Schimbati piesa"          │
    _delay_ms(3000)                 │
           │                        │
           └───────────┬────────────┘
                       │
               piese_total++
               LCD_afiseaza_statistici()
                       │
              piese_total % 5 == 0?
                  DA ──► SD_afiseaza_istoric()
                  NU ──► _delay_ms(2000)
                       │
                       ▼
              INCEPUT CICLU URMATOR
```

---