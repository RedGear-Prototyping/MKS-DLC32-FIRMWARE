#pragma once

/*
  Link.h - Gesicherte Verbindung zum Bedienpanel (CLIENT_SERIAL)

  Panel -> GRBL:  #2AG1X100*9F3C   Zeilennummer 2A, Inhalt, CRC
  GRBL -> Panel:  +2A*....         Zeile 2A ist gueltig und wird ausgefuehrt
                  -2A*....         Zeile ungueltig, Zeile 2A (erneut) senden
                  -00*....         keine Sitzung (GRBL wurde zurueckgesetzt)
                  -FF*....         Ueberwachung hat pausiert. Das Panel bestaetigt mit "#FF", danach geht die
                                   Sitzung normal weiter. Fortgesetzt wird erst mit "~".
                  ok:2A*....       Zeile 2A ist abgearbeitet
                  error:20:2A*.... Zeile 2A wurde mit Fehler 20 abgelehnt
                  <Text>*....      alle anderen Meldungen

  - CRC-16/CCITT-FALSE, 4 Hex-Ziffern. Gerechnet wird ueber alles vor dem "*" (ohne "#"), ohne Bytes
    ab 0x80: Das sind per USB empfangene Zeichen, die zum Panel durchgereicht werden.
  - Nummern: 01 bis FE, danach wieder 01. "#00" beginnt eine neue Sitzung, naechste Zeile ist dann 01.
    "#00R" folgt auf einen Reset: Ist GRBL noch in der alten Sitzung, ging das Byte 0x18 verloren und
    GRBL fuehrt den Reset jetzt aus.
  - Wird die letzte Zeile wiederholt, wird sie nicht noch einmal ausgefuehrt, nur erneut beantwortet.
    Das Panel fragt so auch nach verlorenen Antworten und zeigt, dass es noch lebt.
  - Echtzeitbefehle (0x84, 0x18, "?", "~" ...) bleiben einzelne Bytes ohne Sicherung.
  - Bis zur ersten gueltigen Zeile nach dem Einschalten gilt das alte Format ohne Nummer und CRC.
*/

// Erzeugt den Mutex, vor der ersten Ausgabe aufrufen
void link_init();

// Empfangenes Zeichen vom Panel (clientCheckTask)
void link_receive(uint8_t data);

// Pausiert, wenn das Plasma an ist und das Panel sich nicht mehr meldet (clientCheckTask)
void link_watchdog();
bool link_tripped();

// Reset: Sitzung ungueltig, nichts annehmen bis link_ready()
void link_reset();
void link_ready();

// Hauptschleife: Entfernt die Kennung am Zeilenanfang. tag ist -1, wenn die Zeile nicht gesichert war.
char* link_begin_line(char* line, uint8_t client, int* tag);
void  link_end_line(Error result, uint8_t client, int tag);

// Ausgabe an das Panel
void link_write(const char* text);
