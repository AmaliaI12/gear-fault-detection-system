#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/delay.h>
#include <stdio.h>
#include <stdint.h>


#define VITEZA_MOTOR          45 
#define INCALZIRE_MOTOR_MS    500

// Card SD — scriere raw, fara filesystem
#define SD_MAGIC              0xDEAD
#define SECTOR_ANTET          0UL
#define SECTOR_DATE           1UL
#define MARIME_INTRARE        8                         //bytes per intrare
#define INTRARI_PE_SECTOR     (512 / MARIME_INTRARE)   // 64 intrari


#define MARIME_LOT            5


// Ceas software — actualizat in ISR Timer1
volatile uint8_t  secunda_curenta = 0;
volatile uint8_t  minut_curent    = 0;
volatile uint8_t  ora_curenta     = 0;

// Statistici piese
volatile uint16_t piese_total    = 0;
volatile uint16_t piese_defecte  = 0;
volatile uint8_t  alarma_activa  = 0;

// Buffer sector SD si contor intrari de log
static uint8_t   bloc_sd[512];
static uint16_t  numar_intrari_log = 0;


static uint16_t prag_adc = 0;


// ADC

void ADC_init(void)
{
    // Referinta AVcc, prescaler /128
    ADMUX  = (1 << REFS0);
    ADCSRA = (1 << ADEN) | (1 << ADPS2) | (1 << ADPS1) | (1 << ADPS0);
}

uint16_t ADC_citeste(uint8_t canal)
{
    ADMUX  = (ADMUX & 0xF8) | (canal & 0x07);
    ADCSRA |= (1 << ADSC);
    while (ADCSRA & (1 << ADSC));
    return ADC;
}


void ceas_software_init(void)
{
    // CTC pe OCR1A, prescaler /1024 => 16MHz/1024 = 15625 Hz
    TCCR1B = (1 << WGM12) | (1 << CS12) | (1 << CS10);
    OCR1A  = 15624;
    TIMSK1 = (1 << OCIE1A);
}

ISR(TIMER1_COMPA_vect)
{
    secunda_curenta++;

    if (secunda_curenta >= 60)
    {
        secunda_curenta = 0;
        minut_curent++;

        if (minut_curent >= 60)
        {
            minut_curent = 0;
            ora_curenta++;

            if (ora_curenta >= 24)
                ora_curenta = 0;
        }
    }
}

void motor_init(void)
{
    DDRB |= (1 << PB4);               // OC2A = iesire PWM 
    DDRA |= (1 << PA0) | (1 << PA1);

    // Fast PWM, non-inverting, prescaler /64
    TCCR2A = (1 << COM2A1) | (1 << WGM21) | (1 << WGM20);
    TCCR2B = (1 << CS22);

    OCR2A = 0;
    PORTA &= ~((1 << PA0) | (1 << PA1));
}

void motor_porneste(uint8_t viteza)
{
    PORTA = (PORTA | (1 << PA0)) & ~(1 << PA1);

    OCR2A = 150;
    _delay_ms(100);

    OCR2A = viteza;
}

void motor_opreste(void)
{
    PORTA &= ~((1 << PA0) | (1 << PA1));
    OCR2A  = 0;
}


void TWI_init(void)
{
    TWSR = 0x00;
    TWBR = 72;             // ~100 kHz la 16 MHz
    TWCR = (1 << TWEN);
}

static void TWI_start(void)
{
    TWCR = (1 << TWINT) | (1 << TWSTA) | (1 << TWEN);
    volatile uint32_t timeout = 40000;
    while (!(TWCR & (1 << TWINT)) && timeout--);
}

static void TWI_stop(void)
{
    TWCR = (1 << TWINT) | (1 << TWSTO) | (1 << TWEN);
    volatile uint32_t timeout = 40000;
    while ((TWCR & (1 << TWSTO)) && timeout--);
}

static void TWI_scrie(uint8_t data)
{
    TWDR = data;
    TWCR = (1 << TWINT) | (1 << TWEN);
    volatile uint32_t timeout = 40000;
    while (!(TWCR & (1 << TWINT)) && timeout--);
}

#define LCD_ADRESA  0x27

static void LCD_scrie_nibble(uint8_t nibble, uint8_t rs)
{
    uint8_t data = (nibble & 0xF0) | rs | (1 << 3);

    TWI_start();
    TWI_scrie(LCD_ADRESA << 1);

    TWI_scrie(data | (1 << 2));
    _delay_us(1);
    TWI_scrie(data & ~(1 << 2));
    _delay_us(50);

    TWI_stop();
}

static void LCD_trimite(uint8_t valoare, uint8_t rs)
{
    LCD_scrie_nibble( valoare & 0xF0,        rs);
    LCD_scrie_nibble((valoare << 4) & 0xF0,  rs);
}

void LCD_init(void)
{
    _delay_ms(50);

    LCD_scrie_nibble(0x30, 0); _delay_ms(5);
    LCD_scrie_nibble(0x30, 0); _delay_us(150);
    LCD_scrie_nibble(0x30, 0); _delay_ms(1);
    LCD_scrie_nibble(0x20, 0);

    LCD_trimite(0x28, 0);   // 2 linii, font 5x8
    LCD_trimite(0x0C, 0);   // Display pornit, cursor ascuns
    LCD_trimite(0x06, 0);   // Cursor se muta la dreapta, fara scroll
    LCD_trimite(0x01, 0); 
    _delay_ms(2);
}

static void LCD_pozitie(uint8_t linie, uint8_t coloana)
{
    uint8_t adresa;

    if (linie == 0)
        adresa = 0x80 | coloana;
    else
        adresa = 0xC0 | coloana;

    LCD_trimite(adresa, 0);
}

static void LCD_print(const char *sir)
{
    while (*sir)
        LCD_trimite((uint8_t)*sir++, 1);
}

static void LCD_print_numar(uint16_t numar)
{
    char buf[6];
    uint8_t i = 0;

    if (numar == 0)
    {
        LCD_trimite('0', 1);
        return;
    }

    while (numar > 0)
    {
        buf[i++] = (numar % 10) + '0';
        numar /= 10;
    }

    while (i > 0)
        LCD_trimite((uint8_t)buf[--i], 1);
}

void LCD_afiseaza_statistici(void)
{
    LCD_trimite(0x01, 0);
    _delay_ms(2);

    LCD_pozitie(0, 0);
    LCD_print("Piese bune: ");
    LCD_print_numar(piese_total - piese_defecte);

    LCD_pozitie(1, 0);
    LCD_print("Defecte:    ");
    LCD_print_numar(piese_defecte);
}

void LCD_afiseaza_mesaj(const char *linia1, const char *linia2)
{
    LCD_trimite(0x01, 0);
    _delay_ms(2);

    LCD_pozitie(0, 0);
    LCD_print(linia1);

    if (linia2 != NULL)
    {
        LCD_pozitie(1, 0);
        LCD_print(linia2);
    }
}

static int USART_putchar(char c, FILE *stream)
{
    if (c == '\n')
        USART_putchar('\r', stream);

    while (!(UCSR0A & (1 << UDRE0)));
    UDR0 = c;
    return 0;
}

FILE iesire_uart = FDEV_SETUP_STREAM(USART_putchar, NULL, _FDEV_SETUP_WRITE);

void USART_init(uint32_t baud)
{
    uint16_t ubrr = (uint16_t)(F_CPU / 16 / baud - 1);
    UBRR0H = (uint8_t)(ubrr >> 8);
    UBRR0L = (uint8_t)(ubrr);
    UCSR0B = (1 << TXEN0);
    UCSR0C = (1 << UCSZ01) | (1 << UCSZ00);
}

void hardware_init(void)
{
    // LED verde PC7
    // LED rosu PC6
    DDRC |= (1 << PC7) | (1 << PC6);

    // Buzzer PH6
    DDRH |= (1 << PH6);

    // Buton reset PE4
    DDRE  &= ~(1 << PE4);
    PORTE |=  (1 << PE4);

    // INT4 pe falling edge
    EICRB = (EICRB | (1 << ISC41)) & ~(1 << ISC40);
    EIMSK |= (1 << INT4);

    PORTC = (PORTC | (1 << PC7)) & ~(1 << PC6);
    PORTH &= ~(1 << PH6);
}

ISR(INT4_vect)
{
    alarma_activa = 0;
}


void SPI_init(void)
{
    // PB0 = CS, PB1 = SCK, PB2 = MOSI out
    // PB3 = MISO in
    DDRB  = (DDRB | (1 << PB0) | (1 << PB1) | (1 << PB2)) & ~(1 << PB3);
    PORTB |= (1 << PB0);   // CS 1 = card neselectat

    SPCR  = (1 << SPE) | (1 << MSTR) | (1 << SPR1) | (1 << SPR0);
    SPSR &= ~(1 << SPI2X);
}

static inline uint8_t SPI_transfer(uint8_t data)
{
    SPDR = data;
    while (!(SPSR & (1 << SPIF)));
    return SPDR;
}

static inline void SD_selecteaza(void)
{
    PORTB &= ~(1 << PB0);
}

static inline void SD_deselecteaza(void)
{
    PORTB |= (1 << PB0);
    SPI_transfer(0xFF);
}


/*
 * Trimite o comanda SD (CMD + argument + CRC) si returneaza
 * primul byte de raspuns R1. Cardul ramane selectat dupa apel.
 */
static uint8_t SD_comanda(uint8_t cmd, uint32_t arg, uint8_t crc)
{
    SD_selecteaza();
    SPI_transfer(0xFF);   // byte de garda

    SPI_transfer(cmd | 0x40);
    SPI_transfer((uint8_t)(arg >> 24));
    SPI_transfer((uint8_t)(arg >> 16));
    SPI_transfer((uint8_t)(arg >>  8));
    SPI_transfer((uint8_t)(arg      ));
    SPI_transfer(crc);

    uint8_t raspuns = 0xFF;
    for (uint8_t i = 0; i < 10; i++)
    {
        raspuns = SPI_transfer(0xFF);
        if (!(raspuns & 0x80))
            break;
    }

    return raspuns;
}

/*
 * Citeste un bloc de 512 bytes din sectorul dat in buf[].
 * Returneaza 1 la succes, 0 la eroare.
 */
uint8_t SD_citesteBloc(uint32_t sector, uint8_t *buf)
{
    uint8_t raspuns = SD_comanda(17, sector, 0xFF);   // CMD17 = READ_SINGLE_BLOCK

    if (raspuns != 0x00)
    {
        SD_deselecteaza();
        printf("CMD17 ESEC: 0x%02X\n", raspuns);
        return 0;
    }

    // Asteptam token-ul de date 0xFE; timeout ~500 ms
    uint16_t timeout = 5000;
    uint8_t  token   = 0xFF;

    while (timeout--)
    {
        token = SPI_transfer(0xFF);
        if (token == 0xFE)
            break;
        _delay_us(100);
    }

    if (token != 0xFE)
    {
        SD_deselecteaza();
        printf("CMD17: timeout token date\n");
        return 0;
    }

    for (uint16_t i = 0; i < 512; i++)
        buf[i] = SPI_transfer(0xFF);

    SPI_transfer(0xFF);
    SPI_transfer(0xFF);

    SD_deselecteaza();
    return 1;
}

/*
 * Scrie un bloc de 512 bytes in sectorul dat din buf[].
 * Returneaza 1 la succes, 0 la eroare.
 */
uint8_t SD_scrieBloc(uint32_t sector, const uint8_t *buf)
{
    uint8_t raspuns = SD_comanda(24, sector, 0xFF);   // CMD24 = WRITE_BLOCK

    if (raspuns != 0x00)
    {
        SD_deselecteaza();
        printf("CMD24 ESEC: 0x%02X\n", raspuns);
        return 0;
    }

    SPI_transfer(0xFF);   // byte idle inainte de token
    SPI_transfer(0xFE);   // token de date

    for (uint16_t i = 0; i < 512; i++)
        SPI_transfer(buf[i]);

    SPI_transfer(0xFF);   // CRC dummy (ignorat)
    SPI_transfer(0xFF);

    uint8_t raspuns_date = SPI_transfer(0xFF);

    if ((raspuns_date & 0x1F) != 0x05)
    {
        SD_deselecteaza();
        printf("CMD24 raspuns date: 0x%02X\n", raspuns_date);
        return 0;
    }

    uint16_t ocupat = 60000;
    while (SPI_transfer(0xFF) == 0x00 && ocupat--);

    SD_deselecteaza();

    if (ocupat > 0)
        return 1;
    else
        return 0;
}

/*
 * Initializarea cardului SD in modul SPI (SDSC si SDHC/SDXC).
 * Returneaza 1 daca initializarea a reusit, 0 altfel.
 */
uint8_t SD_init(void)
{
    SPI_init();
    _delay_ms(100);

    // Minim 74 clock-uri cu CS ridicat pentru a trezi cardul 
    SD_deselecteaza();
    for (uint8_t i = 0; i < 10; i++)
        SPI_transfer(0xFF);

    uint8_t  raspuns;
    uint16_t timeout;

    /* CMD0 — reset, intra in modul SPI */
    timeout = 1000;
    do
    {
        raspuns = SD_comanda(0, 0, 0x95);
        SD_deselecteaza();
    }
    while (raspuns != 0x01 && --timeout);

    if (raspuns != 0x01)
    {
        printf("CMD0 ESEC: 0x%02X\n", raspuns);
        return 0;
    }
    printf("CMD0 OK\n");

    /* CMD8 — verifica tensiunea de alimentare (necesar pentru SDHC/SDXC) */
    raspuns = SD_comanda(8, 0x000001AA, 0x87);

    if (raspuns == 0x01)
    {
        uint8_t r7[4];
        for (uint8_t i = 0; i < 4; i++)
            r7[i] = SPI_transfer(0xFF);
        SD_deselecteaza();

        if (r7[2] != 0x01 || r7[3] != 0xAA)
        {
            printf("CMD8: tensiune incompatibila\n");
            return 0;
        }
    }
    else
    {
        SD_deselecteaza();
        printf("CMD8 ESEC: 0x%02X\n", raspuns);
        return 0;
    }
    printf("CMD8 OK\n");

    /* ACMD41 — initializare (HCS = 1 pentru suport SDHC) */
    timeout = 20000;
    do
    {
        SD_comanda(55, 0, 0xFF);
        SD_deselecteaza();                        /* prefix APP_CMD */
        raspuns = SD_comanda(41, 0x40000000, 0xFF);
        SD_deselecteaza();
        _delay_ms(1);
    }
    while (raspuns != 0x00 && --timeout);

    if (raspuns != 0x00)
    {
        printf("ACMD41 ESEC: 0x%02X\n", raspuns);
        return 0;
    }
    printf("ACMD41 OK\n");

    /* CMD58 — citeste registrul OCR (confirma tipul cardului) */
    SD_comanda(58, 0, 0xFF);
    for (uint8_t i = 0; i < 4; i++)
        SPI_transfer(0xFF);
    SD_deselecteaza();
    printf("CMD58 OK\n");

    /* Crestem viteza SPI la maxim dupa initializare */
    SPCR &= ~((1 << SPR1) | (1 << SPR0));
    SPSR |=  (1 << SPI2X);   /* F_CPU / 2 */

    return 1;
}


/* =========================================================
 *  LOGGING PE CARD SD (format raw, fara filesystem)
 *
 *  Sector 0 = antet:  [magic 2B][numar_intrari 2B][rezervat...]
 *  Sector 1+ = date:  [ora 1B][min 1B][sec 1B][total HB][total LB]
 *                     [defecte HB][defecte LB][0xAA marker]
 * ========================================================= */

void SD_log_init(void)
{
    if (!SD_citesteBloc(SECTOR_ANTET, bloc_sd))
    {
        printf("Log: citire antet esec, pornire de la zero\n");
        numar_intrari_log = 0;
        return;
    }

    uint16_t magic = ((uint16_t)bloc_sd[0] << 8) | bloc_sd[1];

    if (magic != SD_MAGIC)
    {
        printf("Log: magic invalid, se creeaza log nou\n");
        numar_intrari_log = 0;
    }
    else
    {
        numar_intrari_log = ((uint16_t)bloc_sd[2] << 8) | bloc_sd[3];
        printf("Log: %u intrari gasite\n", numar_intrari_log);
    }
}

void SD_scrie_log(uint8_t ora, uint8_t minut, uint8_t secunda)
{
    uint32_t sector = SECTOR_DATE + (numar_intrari_log / INTRARI_PE_SECTOR);
    uint16_t offset = (numar_intrari_log % INTRARI_PE_SECTOR) * MARIME_INTRARE;

    /* Citim sectorul, modificam intrarea, scriem inapoi (read-modify-write) */
    if (!SD_citesteBloc(sector, bloc_sd))
    {
        printf("Log: citire sector %lu esec\n", sector);
        return;
    }

    bloc_sd[offset + 0] = ora;
    bloc_sd[offset + 1] = minut;
    bloc_sd[offset + 2] = secunda;
    bloc_sd[offset + 3] = (uint8_t)(piese_total    >> 8);
    bloc_sd[offset + 4] = (uint8_t)(piese_total        );
    bloc_sd[offset + 5] = (uint8_t)(piese_defecte  >> 8);
    bloc_sd[offset + 6] = (uint8_t)(piese_defecte      );
    bloc_sd[offset + 7] = 0xAA;

    if (!SD_scrieBloc(sector, bloc_sd))
    {
        printf("Log: scriere sector %lu esec\n", sector);
        return;
    }

    numar_intrari_log++;

    /* Actualizam antetul cu noul numar de intrari */
    if (!SD_citesteBloc(SECTOR_ANTET, bloc_sd))
        return;

    bloc_sd[0] = (uint8_t)(SD_MAGIC            >> 8);
    bloc_sd[1] = (uint8_t)(SD_MAGIC                );
    bloc_sd[2] = (uint8_t)(numar_intrari_log   >> 8);
    bloc_sd[3] = (uint8_t)(numar_intrari_log       );

    SD_scrieBloc(SECTOR_ANTET, bloc_sd);

    printf("Log: intrarea #%u salvata la %02d:%02d:%02d\n",
           numar_intrari_log, ora, minut, secunda);
}

void SD_afiseaza_istoric(void)
{
    printf("\n ISTORIC DEFECTE (%u intrari)\n", numar_intrari_log);

    if (numar_intrari_log == 0)
    {
        printf("(gol)\n");
        return;
    }

    uint16_t ramas  = numar_intrari_log;
    uint32_t sector = SECTOR_DATE;

    while (ramas > 0)
    {
        if (!SD_citesteBloc(sector, bloc_sd))
        {
            printf("Citire sector %lu esec\n", sector);
            break;
        }

        uint16_t in_sector;

        if (ramas > INTRARI_PE_SECTOR)
            in_sector = INTRARI_PE_SECTOR;
        else
            in_sector = ramas;

        for (uint16_t i = 0; i < in_sector; i++)
        {
            uint16_t off = i * MARIME_INTRARE;

            if (bloc_sd[off + 7] != 0xAA)
                continue;   // intrare corupta, o sarim

            uint16_t total_piese  = ((uint16_t)bloc_sd[off + 3] << 8) | bloc_sd[off + 4];
            uint16_t total_defecte= ((uint16_t)bloc_sd[off + 5] << 8) | bloc_sd[off + 6];

            printf("  [%02d:%02d:%02d]  total=%-4u  defecte=%u\n",
                   bloc_sd[off + 0],
                   bloc_sd[off + 1],
                   bloc_sd[off + 2],
                   total_piese,
                   total_defecte);
        }

        ramas -= in_sector;
        sector++;
    }

    printf("=== SFARSIT ISTORIC ===\n\n");
}


static void alarma_porneste(void)
{
    PORTC = (PORTC & ~(1 << PC7)) | (1 << PC6);
    alarma_activa = 1;

    while (alarma_activa)
    {
        PORTH ^= (1 << PH6);
        _delay_us(500);
    }

    PORTC = (PORTC | (1 << PC7)) & ~(1 << PC6);
}


static uint8_t citiri_consecutive_gol = 0;

uint8_t detector_update(uint16_t valoare_adc)
{
    if (valoare_adc > prag_adc)
    {
        citiri_consecutive_gol = 0;
        return 0;
    }
    else
    {
        citiri_consecutive_gol++;

        if (citiri_consecutive_gol > 4)
            return 1;

        return 0;
    }
}


int main(void)
{
    USART_init(9600);
    stdout = &iesire_uart;

    TWI_init();
    LCD_init();
    hardware_init();
    motor_init();
    ADC_init();

    ora_curenta     = 8;
    minut_curent    = 30;
    secunda_curenta = 0;

    ceas_software_init();
    sei();

    LCD_afiseaza_statistici();
    printf("Sistem initializat. Se incepe detectia...\n");

    if (SD_init())
    {
        SD_log_init();
    }
    else
    {
        printf("ATENTIE: card SD indisponibil, logging dezactivat.\n");
    }

    while (1)
    {
        prag_adc = ADC_citeste(0);
        printf("Prag ADC: %d\n", prag_adc);

        motor_porneste(VITEZA_MOTOR);
        _delay_ms(INCALZIRE_MOTOR_MS);

        uint8_t dinte_lipsa = 0;
        for (uint16_t i = 0; i < 250 && !dinte_lipsa; i++)
        {
            uint16_t valoare_senzor = ADC_citeste(0);
            printf("%d ", valoare_senzor);
            dinte_lipsa = detector_update(valoare_senzor);
            _delay_ms(2);
        }

        piese_total++;

        if (dinte_lipsa)
        {
            piese_defecte++;
            printf("\nDEFECT DETECTAT\n");
            printf("Timp: %02d:%02d:%02d\n", ora_curenta, minut_curent, secunda_curenta);

            LCD_afiseaza_mesaj("PIESA DEFECTA!", "Asteptare reset.");
            SD_scrie_log(ora_curenta, minut_curent, secunda_curenta);
            LCD_afiseaza_statistici();

            motor_opreste();
            LCD_afiseaza_mesaj("PIESA DEFECTA", "");
            alarma_porneste();

            LCD_afiseaza_mesaj("Stand repornit", "Schimbati piesa");
            _delay_ms(3000);
        }
        else
        {
            motor_opreste();
            LCD_afiseaza_mesaj("PIESA OK", "Schimbati piesa");
            _delay_ms(3000);
        }

        LCD_afiseaza_statistici();

        if (piese_total % MARIME_LOT == 0)
        {
            printf("\n--- %u piese procesate in lotul curent ---\n", MARIME_LOT);
            SD_afiseaza_istoric();

            LCD_afiseaza_mesaj("Reluare in", "5 secunde...");
            _delay_ms(3000);

            LCD_afiseaza_statistici();
        }
        else
        {
            _delay_ms(2000);
        }
    }

    return 0;
}