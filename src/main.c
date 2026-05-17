#define F_CPU 16000000UL
#include <avr/io.h>
#include <util/delay.h>
#include <avr/interrupt.h>

volatile uint16_t piese_bune = 0;
volatile uint16_t piese_defecte = 0;
volatile uint8_t alarma_activa = 0;

// Initilizare protocol TWI (I2C) pe registre
void TWI_init(void) {
    TWSR = 0x00; // Prescaler = 1
    TWBR = 72;   // SCL frecventa = 100kHz pentru oscilator de 16MHz
    TWCR = (1 << TWEN); // Activeaza modulul TWI hardware
}

// Operatii de baza pentru I2C
void TWI_start(void) {
    TWCR = (1 << TWINT) | (1 << TWSTA) | (1 << TWEN);
    while (!(TWCR & (1 << TWINT))); // Asteapta finalizarea transmiterii
}

void TWI_stop(void) {
    TWCR = (1 << TWINT) | (1 << TWSTO) | (1 << TWEN);
    while (TWCR & (1 << TWSTO)); // Asteapta finalizarea stopului
}

void TWI_write(uint8_t data) {
    TWDR = data; // Incarca datele in registru
    TWCR = (1 << TWINT) | (1 << TWEN);
    while (!(TWCR & (1 << TWINT))); // Asteapta finalizarea scrierii
}

// Trimite date catre ecran prin backpack-ul PCF8574 (Adresa I2C standard 0x27)
void LCD_write_nibble(uint8_t nibble, uint8_t rs) {
    // Adresa 0x27 mutata la stanga cu 1 bit pentru operatia de scriere (Write = 0)
    uint8_t adresa_write = (0x27 << 1); 
    uint8_t data = (nibble & 0xF0) | rs | (1 << 3); // Bit 3 controleaza backlight-ul (pornit)
    
    TWI_start();
    TWI_write(adresa_write);
    
    // Generare puls pe pinul Enable (Bit 2 pe PCF8574)
    TWI_write(data | (1 << 2)); // Enable HIGH
    _delay_us(1);
    TWI_write(data & ~(1 << 2)); // Enable LOW
    _delay_us(50);
    
    TWI_stop();
}

void LCD_send(uint8_t value, uint8_t rs) {
    LCD_write_nibble(value & 0xF0, rs);       // Trimite jumatatea superioara
    LCD_write_nibble((value << 4) & 0xF0, rs); // Trimite jumatatea inferioara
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
    LCD_write_nibble(0x20, 0); // Seteaza modul pe 4 biti
    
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
    LCD_print("Bune: ");
    LCD_print_int(piese_bune);
    
    LCD_set_cursor(1, 0);
    LCD_print("Defecte: ");
    LCD_print_int(piese_defecte);
}

// Initializare pini si intrerupere externa INT4
void init_hardware(void) {
    // Seteaza PC7 (LED Verde) si PC6 (LED Rosu) ca iesiri
    DDRC |= (1 << PC7) | (1 << PC6);
    
    // Seteaza PH6 (Buzzer) ca iesire
    DDRH |= (1 << PH6);
    
    // Seteaza PE4 (Buton Reset / INT4) ca intrare
    DDRE &= ~(1 << PE4);
    // Activeaza rezistenta de pull-up interna pe PE4
    PORTE |= (1 << PE4);
    
    // Configurare intrerupere INT4 pe Falling Edge (front cazator la apasare)
    EICRB |= (1 << ISC41);
    EICRB &= ~(1 << ISC40);
    
    // Activeaza masca pentru intreruperea externa INT4
    EIMSK |= (1 << INT4);
    
    // Stare initiala LED-uri
    PORTC |= (1 << PC7);   // LED Verde pornit
    PORTC &= ~(1 << PC6);  // LED Rosu oprit
    PORTH &= ~(1 << PH6);  // Buzzer oprit
}

// Vectorul de intrerupere hardware pentru butonul de reset (INT4)
ISR(INT4_vect) {
    if (alarma_activa == 1) {
        alarma_activa = 0; // Opreste starea de alarma, deblocand bucla main
    }
}

int main(void) {
    TWI_init();
    LCD_init();
    init_hardware();
    
    // Activeaza intreruperile globale
    sei();
    
    update_display();
    
    while (1) {
        _delay_ms(3000);
        piese_bune++;
        update_display();
        
        if (piese_bune % 3 == 0) {
            
            piese_defecte++;
            update_display();
            
            PORTC &= ~(1 << PC7);
            PORTC |= (1 << PC6);
            
            alarma_activa = 1; // flag de alarma
 
            while (alarma_activa == 1) {
                PORTH |= (1 << PH6);
                _delay_us(500);
                PORTH &= ~(1 << PH6);
                _delay_us(500);
            }
            
            PORTC |= (1 << PC7);
            PORTC &= ~(1 << PC6);
            update_display();
        }
    }
    return 0;
}