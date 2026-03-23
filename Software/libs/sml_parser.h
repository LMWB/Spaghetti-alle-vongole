#ifndef SML_PARSER_H_
#define SML_PARSER_H_

#include <stdint.h>
#include <string.h>
#include <stdbool.h>

#define NO_FPU

// OBIS Definitionen
#define OBIS_LEN 6
extern const uint8_t OBIS_TOTAL_IMPORT[OBIS_LEN]; // 1.8.0
extern const uint8_t OBIS_TOTAL_EXPORT[OBIS_LEN]; // 2.8.0
extern const uint8_t OBIS_CURR_POWER[OBIS_LEN];   // 16.7.0
extern const uint8_t OBIS_VOLTAGE_L1[OBIS_LEN];   // 32.7.0

#ifdef FPU
typedef struct {
    double   current_power_w;    // Wirkleistung (negativ = Einspeisung)
    double   total_import_wh;    // Zählerstand Bezug
    double   total_export_wh;    // Zählerstand Einspeisung
    double   voltage_l1_v;       // Spannung Phase 1
    bool     data_valid;
} SML_Values_t;

/**
 * @brief Parst einen kompletten SML-Buffer und füllt die Struktur
 * @param buffer Der Rohdaten-Buffer vom UART
 * @param len Länge des Buffers
 * @param dest Zielstruktur für die Ergebnisse
 */
void SML_Parse_Buffer(uint8_t *buffer, uint16_t len, SML_Values_t *dest);
#endif

#ifdef NO_FPU
typedef struct {
    int32_t  power_mw;           // Wirkleistung in Milliwatt (negativ = Einspeisung)
    uint64_t energy_import_wh;   // Zählerstand Bezug in Wattstunden
    uint64_t energy_export_wh;   // Zählerstand Einspeisung in Wattstunden
    uint32_t voltage_mv;         // Spannung in Millivolt
    bool     data_valid;
} SML_Values_t;

void SML_Parse_Buffer(uint8_t *buffer, uint16_t len, SML_Values_t *dest);
#endif




#endif /* SML_PARSER_H_ */
