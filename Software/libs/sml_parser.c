#include "sml_parser.h"
#include <string.h>

const uint8_t OBIS_TOTAL_IMPORT[] = {0x01, 0x00, 0x01, 0x08, 0x00, 0xFF};
const uint8_t OBIS_TOTAL_EXPORT[] = {0x01, 0x00, 0x02, 0x08, 0x00, 0xFF};
const uint8_t OBIS_CURR_POWER[]   = {0x01, 0x00, 0x10, 0x07, 0x00, 0xFF};
const uint8_t OBIS_VOLTAGE_L1[]   = {0x01, 0x00, 0x20, 0x07, 0x00, 0xFF};


typedef enum {
    SML_WAIT_START,
    SML_COLLECTING,
    SML_LOCKED
} sml_state_t;

volatile sml_state_t parser_state = SML_WAIT_START;
uint8_t sml_buffer[512]; // Groß genug für ein Telegramm
uint16_t sml_idx = 0;
uint32_t start_sequence_detect = 0;

/* to be used in palftform interrupt */
void SML_UART_IRQHandler(uint8_t byte) {
	switch (parser_state) {
	case SML_WAIT_START:
		// Schieberegister-Logik um 1B 1B 1B 1B zu finden
		start_sequence_detect = (start_sequence_detect << 8) | byte;
		if (start_sequence_detect == 0x1B1B1B1B) {
			// Sequenz gefunden! Buffer füllen
			sml_idx = 0;
			sml_buffer[sml_idx++] = 0x1B;
			sml_buffer[sml_idx++] = 0x1B;
			sml_buffer[sml_idx++] = 0x1B;
			sml_buffer[sml_idx++] = 0x1B;
			parser_state = SML_COLLECTING;
		}
		break;

	case SML_COLLECTING:
		sml_buffer[sml_idx++] = byte;
		// Prüfung auf Ende-Sequenz 1B 1B 1B 1B 1A (plus CRC)
		// Oder einfacher: Time-out oder Puffer voll Schutz
		if (sml_idx >= 8
				&& memcmp(&sml_buffer[sml_idx - 8], "\x1b\x1b\x1b\x1b\x1a", 5)
						== 0) {
			// Noch 3 Bytes warten (CRC + Füllbytes)
			// Dann:
			parser_state = SML_LOCKED; // Flag für Main-Loop: "Daten bereit!"
		}
		break;

	case SML_LOCKED:
		// Ignoriere Bytes, bis Main-Loop fertig ist
		break;
	}
}


#ifdef FPU
/**
 * @brief Hilfsfunktion zum Berechnen von 10^x für den Scaler
 */
static double sml_apply_scaler(int64_t raw, int8_t scaler) {
    double value = (double)raw;
    if (scaler == 0) return value;
    if (scaler > 0) {
        for (int i = 0; i < scaler; i++) value *= 10.0;
    } else {
        for (int i = 0; i > scaler; i--) value /= 10.0;
    }
    return value;
}

/**
 * @brief Kern-Funktion: Sucht OBIS und extrahiert skalierten Wert
 */
static bool sml_get_value(uint8_t *buffer, uint16_t buf_len, const uint8_t *obis, double *result) {
    for (uint16_t i = 0; i < (buf_len - 10); i++) {
        if (memcmp(&buffer[i], obis, OBIS_LEN) == 0) {
            uint8_t *p = &buffer[i + OBIS_LEN];

            // 1. Überspringe optionale Status/Zeit-Felder (0x01)
            while (*p == 0x01 && p < (buffer + buf_len)) p++;

            // 2. Einheit extrahieren (optional, meist 0x62 XX)
            if ((*p & 0xF0) == 0x60) p += (*p & 0x0F);

            // 3. Scaler extrahieren (meist 0x52 XX)
            int8_t scaler = 0;
            if (*p == 0x52) {
                scaler = (int8_t)*(p + 1);
                p += 2;
            }

            // 4. Wert extrahieren (Integer 0x5x oder Unsigned 0x6x)
            uint8_t type = (*p >> 4) & 0x07;
            uint8_t len = *p & 0x0F;
            p++; // Header weg

            if (len <= 1) return false; // Kein Wert vorhanden

            int64_t raw_value = 0;
            bool is_signed = (type == 0x05);

            // Byte-Reihenfolge ist Big-Endian
            for (int j = 0; j < (len - 1); j++) {
                raw_value = (raw_value << 8) | *p++;
            }

            // Vorzeichen-Korrektur (Two's Complement) für Signed Integers
            if (is_signed) {
                uint8_t bits = (len - 1) * 8;
                if (raw_value & (1ULL << (bits - 1))) {
                    raw_value -= (1ULL << bits);
                }
            }

            *result = sml_apply_scaler(raw_value, scaler);
            return true;
        }
    }
    return false;
}

void SML_Parse_Buffer(uint8_t *buffer, uint16_t len, SML_Values_t *dest) {
    dest->data_valid = false;

    // Wir suchen die wichtigsten Werte
    bool p = sml_get_value(buffer, len, OBIS_CURR_POWER, &dest->current_power_w);
    bool i = sml_get_value(buffer, len, OBIS_TOTAL_IMPORT, &dest->total_import_wh);
    bool e = sml_get_value(buffer, len, OBIS_TOTAL_EXPORT, &dest->total_export_wh);
    sml_get_value(buffer, len, OBIS_VOLTAGE_L1, &dest->voltage_l1_v);

    if (p && i && e) {
        dest->data_valid = true;
    }
}
#endif

#ifdef NO_FPU

/**
 * @brief Skaliert den Rohwert auf die Ziel-Einheit (Milli-Einheiten)
 * Beispiel: 188W mit Scaler -1 -> 18.8W -> 18800mW
 */
static int64_t scale_to_milli(int64_t raw, int8_t scaler) {
    // Ziel ist immer "Milli" (Faktor 1000 zum Ganzen)
    // Neuer Exponent = scaler + 3
    int8_t effective_scaler = scaler + 3;

    if (effective_scaler == 0) return raw;

    if (effective_scaler > 0) {
        for (int i = 0; i < effective_scaler; i++) raw *= 10;
    } else {
        for (int i = 0; i > effective_scaler; i--) raw /= 10;
    }
    return raw;
}

static bool sml_get_int_value(uint8_t *buffer, uint16_t buf_len, const uint8_t *obis, int64_t *result, bool is_milli) {
    for (uint16_t i = 0; i < (buf_len - 12); i++) {
        if (memcmp(&buffer[i], obis, 6) == 0) {
            uint8_t *p = &buffer[i + 6];

            while (*p == 0x01 && p < (buffer + buf_len)) p++;

            if ((*p & 0xF0) == 0x60) p += (*p & 0x0F); // Unit skip

            int8_t scaler = 0;
            if (*p == 0x52) {
                scaler = (int8_t)*(p + 1);
                p += 2;
            }

            uint8_t type = (*p >> 4) & 0x07;
            uint8_t len = *p & 0x0F;
            p++;

            if (len <= 1) return false;

            int64_t raw_value = 0;
            for (int j = 0; j < (len - 1); j++) {
                raw_value = (raw_value << 8) | *p++;
            }

            // Vorzeichen-Korrektur für Typ 0x05 (Signed Integer)
            if (type == 0x05) {
                uint8_t bits = (len - 1) * 8;
                if (raw_value & (1ULL << (bits - 1))) {
                    raw_value -= (1ULL << bits);
                }
            }

            if (is_milli) {
                *result = scale_to_milli(raw_value, scaler);
            } else {
                // Für Zählerstände (Wh) nutzen wir oft direkt Wh,
                // da mWh bei 64-Bit schnell unübersichtlich wird.
                // Wir passen den Scaler so an, dass wir bei Wh landen.
                int8_t wh_scaler = scaler;
                if (wh_scaler > 0) while(wh_scaler--) raw_value *= 10;
                if (wh_scaler < 0) while(wh_scaler++) raw_value /= 10;
                *result = raw_value;
            }
            return true;
        }
    }
    return false;
}

void SML_Parse_Buffer(uint8_t *buffer, uint16_t len, SML_Values_t *dest) {
    int64_t temp;

    // Leistung in Milliwatt
    if (sml_get_int_value(buffer, len, OBIS_CURR_POWER, &temp, true)) {
        dest->power_mw = (int32_t)temp;
        dest->data_valid = true;
    }

    // Zählerstände in Wh (64 Bit)
    if (sml_get_int_value(buffer, len, OBIS_TOTAL_IMPORT, &temp, false)) {
        dest->energy_import_wh = (uint64_t)temp;
    }
    if (sml_get_int_value(buffer, len, OBIS_TOTAL_EXPORT, &temp, false)) {
        dest->energy_export_wh = (uint64_t)temp;
    }

    // Spannung in Millivolt
    if (sml_get_int_value(buffer, len, OBIS_VOLTAGE_L1, &temp, true)) {
        dest->voltage_mv = (uint32_t)temp;
    }
}
#endif

void sml_parser_demo(void) {

	SML_Values_t myMeterData;
	extern uint8_t sml_buffer[512]; 		// Dein Puffer aus dem Interrupt
	extern volatile bool sml_data_ready; 	// Flag vom Interrupt

	if (sml_data_ready) {
		SML_Parse_Buffer(sml_buffer, 512, &myMeterData);

		if (myMeterData.data_valid) {
			// Jetzt kannst du die Daten nutzen!

//			if (myMeterData.current_power_w < 0) {
//				// Balkonkraftwerk produziert Überschuss!
//			}

			if (myMeterData.power_mw < 0) {
				// Balkonkraftwerk produziert Überschuss!
			}
		}
		sml_data_ready = false; // Bereit für das nächste Telegramm
	}
}

