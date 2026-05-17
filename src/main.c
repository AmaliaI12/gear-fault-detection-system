#define F_CPU 16000000UL
#include <avr/io.h>
#include <util/delay.h>
#include <avr/interrupt.h>

volatile uint16_t piese_total = 0;
volatile uint16_t piese_defecte = 0;
volatile uint8_t alarma_activa = 0;

// Initilizare protocol TWI
void TWI_init(void) {
    TWSR = 0x00;
    TWBR = 72;
    TWCR = (1 << TWEN); 
}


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


int main(void) {
    TWI_init();
    LCD_init();
    init_hardware();
    motor_init();
    
    sei();
    update_display();
    
    while (1) {
        motor_start(150); 
        
        _delay_ms(3000);
        piese_total++;
        update_display();
        
        if (piese_total % 3 == 0) {
            
            piese_defecte++;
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
            
        }
    }
    return 0;
}