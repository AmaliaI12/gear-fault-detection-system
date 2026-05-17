#define F_CPU 16000000UL
#include <avr/io.h>
#include <util/delay.h>
#include <avr/interrupt.h>
#include <stdio.h> 

volatile uint16_t piese_total = 0;
volatile uint16_t piese_defecte = 0;
volatile uint8_t alarma_activa = 0;

volatile uint8_t secunda_curenta = 0;
volatile uint8_t minut_curent = 0;
volatile uint8_t ora_curenta = 0;


// Initilizare protocol TWI
void TWI_init(void) {
    TWSR = 0x00;
    TWBR = 72;
    TWCR = (1 << TWEN); 
}

uint8_t TWI_start(void) {
    TWCR = (1 << TWINT) | (1 << TWSTA) | (1 << TWEN);
    volatile uint32_t timeout = 40000;
    while (!(TWCR & (1 << TWINT)) && timeout > 0) timeout--;
    return (timeout > 0);
}

void TWI_stop(void) {
    TWCR = (1 << TWINT) | (1 << TWSTO) | (1 << TWEN);
    volatile uint32_t timeout = 40000;
    while ((TWCR & (1 << TWSTO)) && timeout > 0) timeout--;
}

uint8_t TWI_write(uint8_t data) {
    TWDR = data;
    TWCR = (1 << TWINT) | (1 << TWEN);
    volatile uint32_t timeout = 40000;
    while (!(TWCR & (1 << TWINT)) && timeout > 0) timeout--;
    return (timeout > 0);
}

uint8_t TWI_read_ack(uint8_t *data) {
    TWCR = (1 << TWINT) | (1 << TWEN) | (1 << TWEA);
    volatile uint32_t timeout = 40000;
    while (!(TWCR & (1 << TWINT)) && timeout > 0) timeout--;
    if (timeout > 0) {
        *data = TWDR;
        return 1;
    }
    return 0;
}

uint8_t TWI_read_nack(uint8_t *data) {
    TWCR = (1 << TWINT) | (1 << TWEN);
    volatile uint32_t timeout = 40000;
    while (!(TWCR & (1 << TWINT)) && timeout > 0) timeout--;
    if (timeout > 0) {
        *data = TWDR;
        return 1;
    }
    return 0;
}



// Trimite date catre ecran prin backpack-ul PCF8574 (Adresa I2C standard 0x27)
void LCD_write_nibble(uint8_t nibble, uint8_t rs) {
    uint8_t adresa_write = (0x27 << 1); 
    uint8_t data = (nibble & 0xF0) | rs | (1 << 3); // Bit 3 controleaza backlight-ul (pornit)
    
    TWI_start();
    TWI_write(adresa_write);
    
    TWI_write(data | (1 << 2));
    _delay_us(1);
    TWI_write(data & ~(1 << 2));
    _delay_us(50);
    
    TWI_stop();
}

void LCD_send(uint8_t value, uint8_t rs) {
    LCD_write_nibble(value & 0xF0, rs);
    LCD_write_nibble((value << 4) & 0xF0, rs);
}

void LCD_command(uint8_t cmd) { LCD_send(cmd, 0); }
void LCD_data(uint8_t data) { LCD_send(data, 1); }

void LCD_init(void) {
    _delay_ms(50);
    LCD_write_nibble(0x30, 0);
    _delay_ms(5);
    LCD_write_nibble(0x30, 0);
    _delay_us(150);
    LCD_write_nibble(0x30, 0);
    _delay_ms(1);
    LCD_write_nibble(0x20, 0);
    
    LCD_command(0x28); // Configurare: 2 linii, font 5x8
    LCD_command(0x0C); // Display pornit, cursor oprit
    LCD_command(0x06); // Auto-incrementare cursor
    LCD_command(0x01); // Sterge ecranul
    _delay_ms(2);
}

void LCD_set_cursor(uint8_t row, uint8_t col) {
    uint8_t masca = (row == 0) ? 0x80 : 0xC0;
    LCD_command(masca | col);
}

void LCD_print(char *str) {
    while (*str) {
        LCD_data(*str++);
    }
}

void LCD_print_int(uint16_t num) {
    char buffer[6];
    int i = 0;
    if (num == 0) {
        LCD_data('0');
        return;
    }
    while (num > 0) {
        buffer[i++] = (num % 10) + '0';
        num /= 10;
    }
    while (i > 0) {
        LCD_data(buffer[--i]);
    }
}

void update_display(void) {
    LCD_command(0x01); // Sterge ecranul
    _delay_ms(2);
    
    LCD_set_cursor(0, 0);
    LCD_print("Piese bune: ");
    LCD_print_int(piese_total-piese_defecte);
    
    LCD_set_cursor(1, 0);
    LCD_print("Defecte: ");
    LCD_print_int(piese_defecte);
}



void USART_init(unsigned int baud) {
    unsigned int ubrr = F_CPU / 16 / baud - 1;
    UBRR0H = (unsigned char)(ubrr >> 8);
    UBRR0L = (unsigned char)ubrr;
    
    UCSR0B = (1 << TXEN0);

    UCSR0C = (1 << UCSZ01) | (1 << UCSZ00);
}

int USART_transmit_printf(char c, FILE *stream) {
    if (c == '\n') {
        USART_transmit_printf('\r', stream);
    }
    while (!(UCSR0A & (1 << UDRE0)));
    UDR0 = c;
    return 0;
}

FILE uart_output = FDEV_SETUP_STREAM(USART_transmit_printf, NULL, _FDEV_SETUP_WRITE);



// Initializare pini si intrerupere externa INT4
void init_hardware(void) {
    // PC7 (LED Verde) si PC6 (LED Rosu)  iesiri
    DDRC |= (1 << PC7) | (1 << PC6);
    
    // PH6 (Buzzer) iesire
    DDRH |= (1 << PH6);
    
    // PE4 (Buton Reset / INT4) intrare
    DDRE &= ~(1 << PE4);
    // Activeaza rezistenta de pull-up
    PORTE |= (1 << PE4);
    
    // Configurare intrerupere INT4 pe Falling Edge
    EICRB |= (1 << ISC41);
    EICRB &= ~(1 << ISC40);
    
    // Activeaza masca pentru intreruperea externa INT4
    EIMSK |= (1 << INT4);
    
    // Stare initiala LED-uri
    PORTC |= (1 << PC7);   // LED Verde pornit
    PORTC &= ~(1 << PC6);  // LED Rosu oprit
    PORTH &= ~(1 << PH6);  // Buzzer oprit
}

ISR(INT4_vect) {
    if (alarma_activa == 1) {
        alarma_activa = 0;
    }
}

// Initializare pini si Timer 2 pentru PWM Motor
void motor_init(void) {
    DDRB |= (1 << PB4);
    
    DDRA |= (1 << PA0) | (1 << PA1);
    
    // Configurare Timer 2 in modul Fast PWM
    TCCR2A = (1 << COM2A1) | (1 << WGM21) | (1 << WGM20);
    
    // prescalerul 64
    TCCR2B = (1 << CS22);
    
    OCR2A = 0;
    
    PORTA &= ~((1 << PA0) | (1 << PA1));
}

void motor_start(uint8_t speed) {
    PORTA |= (1 << PA0);  // IN1 = HIGH
    PORTA &= ~(1 << PA1); // IN2 = LOW
    
    OCR2A = speed; 
}

void motor_stop(void) {
    PORTA &= ~((1 << PA0) | (1 << PA1));
    OCR2A = 0;
}


uint32_t sector_curent_log = 1000;

void SPI_init(void) {
    DDRB |= (1 << PB0) | (1 << PB1) | (1 << PB2);
    DDRB &= ~(1 << PB3);
    PORTB |= (1 << PB0); // CS pe HIGH
    SPCR = (1 << SPE) | (1 << MSTR) | (1 << SPR0);
    
    for (uint8_t i = 0; i < 10; i++) {
        SPDR = 0xFF;
        while (!(SPSR & (1 << SPIF)));
    }
}

uint8_t SPI_transfer(uint8_t data) {
    SPDR = data;
    while (!(SPSR & (1 << SPIF)));
    return SPDR;
}

uint8_t SD_comanda(uint8_t cmd, uint32_t arg, uint8_t crc) {
    PORTB &= ~(1 << PB0); 
    SPI_transfer(0xFF);
    SPI_transfer(cmd | 0x40);
    SPI_transfer((uint8_t)(arg >> 24));
    SPI_transfer((uint8_t)(arg >> 16));
    SPI_transfer((uint8_t)(arg >> 8));
    SPI_transfer((uint8_t)(arg));
    SPI_transfer(crc);

    uint8_t raspuns;
    for (uint8_t i = 0; i < 10; i++) {
        raspuns = SPI_transfer(0xFF);
        if ((raspuns & 0x80) == 0) break;
    }
    return raspuns;
}

void SD_scrie_log_raw(uint8_t ora, uint8_t minut, uint8_t secunda) {
    uint8_t buffer[512];
    for(uint16_t i = 0; i < 512; i++) buffer[i] = 0x00; // Curata bufferul
    
    sprintf((char*)buffer, "Piesa defecta gasita la ora: %02d:%02d:%02d\r\n", ora, minut, secunda);

    if (SD_comanda(24, sector_curent_log, 0xFF) == 0x00) {
        SPI_transfer(0xFF);
        SPI_transfer(0xFE); // Token start
        
        for (uint16_t i = 0; i < 512; i++) SPI_transfer(buffer[i]);
        
        SPI_transfer(0xFF);
        SPI_transfer(0xFF);
        
        uint8_t confirmare = SPI_transfer(0xFF);
        if ((confirmare & 0x1F) == 0x05) {
            while(SPI_transfer(0xFF) == 0x00); // Asteapta finalizarea scrierii flash
            sector_curent_log++; 
            printf("Succes: Log scris in sectorul %lu\n", sector_curent_log - 1);
        } else {
            printf("Eroare la scriere SD!\n");
        }
    }
    PORTB |= (1 << PB0); // Elibereaza cardul
}


void ceas_software_init(void) {
    TCCR1B |= (1 << WGM12);
    OCR1A = 15624;
    TIMSK1 |= (1 << OCIE1A);
    TCCR1B |= (1 << CS12) | (1 << CS10);
}

ISR(TIMER1_COMPA_vect) {
    secunda_curenta++;
    
    if (secunda_curenta >= 60) {
        secunda_curenta = 0;
        minut_curent++;
        
        if (minut_curent >= 60) {
            minut_curent = 0;
            ora_curenta++;
            
            if (ora_curenta >= 24) {
                ora_curenta = 0;
            }
        }
    }
}


int main(void) {
    USART_init(9600);
    stdout = &uart_output;

    TWI_init();
    LCD_init();
    init_hardware();
    motor_init();
    // SPI_init();

    ora_curenta = 8;
    minut_curent = 30;
    secunda_curenta = 0;
    ceas_software_init();
    
    sei();
    update_display();
    
    while (1) {
        motor_start(150); 
        
        _delay_ms(3000);
        piese_total++;

        update_display();
        
        if (piese_total % 3 == 0) {
            
            piese_defecte++;

            printf("\n-- ALARMA DECLANSATA --\n");
            printf("Timp inregistrat: %02d:%02d:%02d\n", ora_curenta, minut_curent, secunda_curenta);            
            // SD_scrie_log_raw(ora_curenta, minut_curent, secunda_curenta);

            update_display();
            
            motor_stop(); 
            
            PORTC &= ~(1 << PC7);
            PORTC |= (1 << PC6);
            alarma_activa = 1;
            
            while (alarma_activa == 1) {
                PORTH |= (1 << PH6); 
                _delay_us(500);
                PORTH &= ~(1 << PH6);
                _delay_us(500);
            }
            
            PORTC |= (1 << PC7); 
            PORTC &= ~(1 << PC6); 
            update_display();
            printf("Banda repornita.\n");
            
        }
    }
    return 0;
}