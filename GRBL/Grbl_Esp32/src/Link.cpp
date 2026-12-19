/*
  Link.cpp - Gesicherte Verbindung zum Bedienpanel, Beschreibung in Link.h
*/

#include "Grbl.h"
#include "Link.h"

static const uint8_t  LINK_SEQ_LAST    = 0xFE;
static const uint8_t  LINK_SEQ_TRIPPED = 0xFF;     // "-FF" Ueberwachung hat pausiert, "#FF" Panel bestaetigt die Pause
static const char     LINK_TAG         = 0x01;     // Kennung am Anfang gesicherter Zeilen in client_buffer
static const int64_t  LINK_TIMEOUT_US  = 5000000;  // Das Panel meldet sich mindestens jede Sekunde
static const uint16_t LINK_LINE_SIZE   = LINE_BUFFER_SIZE;

extern WebUI::InputBuffer client_buffer[CLIENT_COUNT];
extern portMUX_TYPE       myMutex;

static volatile bool    active  = false;  // Panel benutzt das gesicherte Format
static volatile bool    ready   = false;  // Hauptschleife laeuft
static volatile bool    synced  = false;  // Sitzung gueltig
static volatile bool    tripped = false;  // Ueberwachung hat ausgeloest
static volatile bool    owner   = false;  // Zuletzt ausgefuehrte Zeile kam vom Panel (nicht von USB)
static volatile uint8_t session = 0;      // Antworten alter Sitzungen verwerfen

static volatile uint8_t  last_seq   = 0;  // Zuletzt angenommene Zeile
static volatile uint32_t done       = 0;  // Letztes Ergebnis: gueltig<<24 | Fehler<<8 | Nummer
static int64_t           last_valid = 0;

static char     rx[LINK_LINE_SIZE];
static uint16_t rx_len      = 0;
static bool     rx_overflow = false;

static SemaphoreHandle_t tx_mutex = NULL;
static char              tx[256];
static uint16_t          tx_len = 0;
static uint16_t          tx_crc = 0xFFFF;
static bool              tx_any = false;  // Aktuelle Zeile hat Inhalt
static bool              tx_cr  = false;  // Letztes Zeichen war CR

static uint16_t crc_add(uint16_t crc, uint8_t c) {
    crc ^= (uint16_t)c << 8;
    for (uint8_t i = 0; i < 8; i++) {
        crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    }
    return crc;
}

static int hex_value(const char* s, uint8_t digits) {
    int value = 0;
    for (uint8_t i = 0; i < digits; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            value = (value << 4) + c - '0';
        } else if (c >= 'A' && c <= 'F') {
            value = (value << 4) + c - 'A' + 10;
        } else {
            return -1;
        }
    }
    return value;
}

void link_init() {
    tx_mutex = xSemaphoreCreateMutex();
}

// Antwort als ganze Zeile in einem Stueck senden, damit keine andere Ausgabe dazwischen geraet
static void link_answer(const char* text) {
    char     out[40];
    uint16_t crc = 0xFFFF;
    for (const char* p = text; *p; p++) {
        crc = crc_add(crc, *p);
    }
    snprintf(out, sizeof(out), "%s*%04X\r\n", text, crc);
    Uart0.write(out);
}

static void link_answer_seq(char type, uint8_t seq) {
    char text[8];
    snprintf(text, sizeof(text), "%c%02X", type, seq);
    link_answer(text);
}

static void link_answer_result(uint32_t result) {
    char    text[24];
    uint8_t seq   = result & 0xFF;
    int     error = (result >> 8) & 0xFFFF;
    if (error == 0) {
        snprintf(text, sizeof(text), "ok:%02X", seq);
    } else {
        snprintf(text, sizeof(text), "error:%d:%02X", error, seq);
    }
    link_answer(text);
}

static uint8_t link_next_seq() {
    return last_seq >= LINK_SEQ_LAST ? 1 : last_seq + 1;
}

static void link_answer_nack() {
    if (!ready) {
        return;
    }
    link_answer_seq('-', tripped ? LINK_SEQ_TRIPPED : (synced ? link_next_seq() : 0));
}

// Sucht "#NN...*CCCC" am Ende der Zeile. Vor dem "#" koennen gestoerte Zeichen stehen.
static char* link_parse(char* line, uint8_t* seq) {
    char* end = strrchr(line, '*');
    if (end == NULL || strlen(end) != 5) {
        return NULL;
    }
    int crc = hex_value(end + 1, 4);
    for (char* start = strchr(line, '#'); start != NULL && start < end; start = strchr(start + 1, '#')) {
        uint16_t sum = 0xFFFF;
        for (char* p = start + 1; p < end; p++) {
            sum = crc_add(sum, *p);
        }
        int number = end - start >= 3 ? hex_value(start + 1, 2) : -1;
        if (sum == crc && number >= 0) {
            *end = '\0';
            *seq = number;
            return start + 3;
        }
    }
    return NULL;
}

// Zeile in einem Stueck an die Hauptschleife uebergeben
static void link_push(const char* tag, const char* text, char eol) {
    vTaskEnterCritical(&myMutex);
    for (const char* p = tag; *p; p++) {
        client_buffer[CLIENT_SERIAL].write((uint8_t)*p);
    }
    for (const char* p = text; *p; p++) {
        client_buffer[CLIENT_SERIAL].write((uint8_t)*p);
    }
    client_buffer[CLIENT_SERIAL].write((uint8_t)eol);
    vTaskExitCritical(&myMutex);
}

// Laeuft ein Programm von der SD-Karte des Controllers, werden keine Zeilen angenommen
static bool link_sd_busy() {
#ifdef ENABLE_SD_CARD
    if (get_sd_state(false) >= SDState::Busy) {
        grbl_msg_sendf(CLIENT_SERIAL, MsgLevel::Info, "SD card job running");
        if (sys.state == State::Idle) {
            set_sd_state(SDState::Idle);
        }
        return true;
    }
#endif
    return false;
}

static void link_receive_frame(uint8_t seq, const char* body) {
    active     = true;
    last_valid = esp_timer_get_time();

    if (!ready) {
        return;  // Reset laeuft noch, das Panel wiederholt die Zeile
    }
    if (seq == 0 && body[0] == 'R' && synced && last_seq != 0) {
        mc_reset();  // Das Reset-Byte (0x18) kam nicht an. Keine Antwort, das Panel wiederholt die Zeile.
        return;
    }
    if (seq == LINK_SEQ_TRIPPED) {
        if (synced) {
            tripped = false;  // Das Panel hat auch pausiert, "~" ist wieder erlaubt
            link_answer_seq('+', seq);
        }
        return;
    }
    if (tripped) {
        link_answer_nack();
        return;
    }
    if (seq == 0) {
        if (!synced || last_seq != 0) {
            session++;
            last_seq = 0;
            done     = 0;
            synced   = true;
        }
        link_answer_seq('+', 0);
        return;
    }
    if (!synced) {
        link_answer_nack();
        return;
    }
    if (seq == last_seq) {
        // Wiederholung: Die Antwort ging verloren oder das Panel fragt nach dem Ergebnis
        uint32_t result = done;
        link_answer_seq('+', seq);
        if ((result >> 24) && (result & 0xFF) == seq) {
            link_answer_result(result);
        }
        return;
    }
    if (seq != link_next_seq()) {
        link_answer_nack();
        return;
    }
    if (client_buffer[CLIENT_SERIAL].availableforwrite() < (int)strlen(body) + 5) {
        return;  // Kein Platz, das Panel wiederholt die Zeile
    }

    last_seq = seq;
    link_answer_seq('+', seq);
    if (link_sd_busy()) {
        uint32_t result = (1UL << 24) | ((uint32_t)Error::AnotherInterfaceBusy << 8) | seq;
        done            = result;
        link_answer_result(result);
        return;
    }
    char tag[5];
    snprintf(tag, sizeof(tag), "%c%c%02X", LINK_TAG, 'A' + session % 26, seq);
    link_push(tag, body, '\n');
}

void link_receive(uint8_t data) {
    if (data != '\r' && data != '\n') {
        if (rx_len < LINK_LINE_SIZE - 1) {
            rx[rx_len++] = data;
        } else {
            rx_overflow = true;
        }
        return;
    }
    bool empty    = rx_len == 0;
    bool overflow = rx_overflow;
    rx[rx_len]    = '\0';
    rx_len        = 0;
    rx_overflow   = false;

    uint8_t seq;
    char*   body = overflow ? NULL : link_parse(rx, &seq);
    if (body != NULL) {
        link_receive_frame(seq, body);
    } else if (active) {
        if (!empty) {
            link_answer_nack();
        }
    } else if (link_sd_busy()) {
        grbl_sendf(CLIENT_SERIAL, "error %d\r\n", Error::AnotherInterfaceBusy);
    } else {
        link_push("", rx, data);  // Altes Format
    }
}

void link_watchdog() {
    if (!synced || tripped || !owner || esp_timer_get_time() - last_valid < LINK_TIMEOUT_US) {
        return;
    }
    if (gc_state.modal.spindle == SpindleState::Disable) {
        return;
    }
    bool restoring = sys.state == State::SafetyDoor && sys.suspend.bit.initiateRestore;  // Wartezeit nach dem Wiederzuenden
    if (sys.state != State::Idle && sys.state != State::Cycle && sys.state != State::Hold && !restoring) {
        return;  // Plasma ist schon aus
    }
    tripped                          = true;  // Sperrt "~", bis das Panel die Pause mit "#FF" bestaetigt, sonst zuendet das Plasma wieder
    sys_rt_exec_state.bit.safetyDoor = true;
    grbl_msg_sendf(CLIENT_SERIAL, MsgLevel::Info, "Panel connection lost");
    grbl_msg_sendf(CLIENT_USB, MsgLevel::Info, "Panel connection lost");
}

bool link_tripped() {
    return tripped;
}

void link_reset() {
    ready   = false;
    synced  = false;
    tripped = false;
    owner   = false;
    session++;
}

void link_ready() {
    if (!sys_rt_exec_state.bit.reset) {
        ready = true;
    }
}

char* link_begin_line(char* line, uint8_t client, int* tag) {
    *tag = -1;
    if (client != CLIENT_SERIAL || line[0] != LINK_TAG || strlen(line) < 4) {
        return line;
    }
    *tag = ((uint8_t)line[1] << 8) | hex_value(line + 2, 2);
    return line + 4;
}

void link_end_line(Error result, uint8_t client, int tag) {
    if (client != CLIENT_INPUT) {
        owner = tag >= 0;
    }
    if (tag < 0) {
        report_status_message(result, client);
        return;
    }
#ifdef ENABLE_SD_CARD
    if (result == Error::Ok && get_sd_state(false) == SDState::BusyPrinting) {
        SD_ready_next = true;  // Die Zeile hat ein Programm von der SD-Karte gestartet
    }
#endif
    if (!synced || (tag >> 8) != 'A' + session % 26) {
        return;  // Sitzung ist inzwischen beendet
    }
    uint32_t value = (1UL << 24) | ((uint32_t)result << 8) | (tag & 0xFF);
    done           = value;
    link_answer_result(value);
}

static void link_flush() {
    tx[tx_len] = '\0';
    if (tx_len > 0) {
        Uart0.write(tx);
    }
    tx_len = 0;
}

void link_write(const char* text) {
    if (!active || tx_mutex == NULL) {
        Uart0.write(text);
        return;
    }
    // Zeilen sammeln und im Ganzen senden, der CRC kommt vor das Zeilenende
    xSemaphoreTake(tx_mutex, portMAX_DELAY);
    for (; *text; text++) {
        uint8_t c = *text;
        if (c == '\n') {
            if (tx_any) {
                tx_len += snprintf(tx + tx_len, 6, "*%04X", tx_crc);
            }
            if (tx_cr) {
                tx[tx_len++] = '\r';  // Zeilenende wie im Original, das Panel zaehlt die Zeichen
            }
            tx[tx_len++] = '\n';
            link_flush();
            tx_crc = 0xFFFF;
            tx_any = false;
            tx_cr  = false;
            continue;
        }
        tx_cr = c == '\r';
        if (tx_cr) {
            continue;
        }
        if (c < 0x80) {
            tx_crc = crc_add(tx_crc, c);
        }
        tx_any       = true;
        tx[tx_len++] = c;
        if (tx_len >= sizeof(tx) - 10) {
            link_flush();
        }
    }
    xSemaphoreGive(tx_mutex);
}
