# Specificația protocolului APD – versiunea 1

Documentul descrie implementarea existentă pe branch-ul main, commit 10b0b5b. Sistemul permite schimbul de mesaje offline între două telefoane conectate prin Wi-Fi la noduri ESP32, care comunică prin ESP-NOW.

## 1. Formatul cadrului

Antetul are 22 de octeți, urmat de payload. Structura C este packed și serializată prin memcpy; valorile multi-octet sunt little-endian pe ESP32 și pe gazdele native little-endian.

| Offset | Octeți | Câmp | Semnificație |
|---:|---:|---|---|
| 0 | 2 | magic | 0xA55A |
| 2 | 1 | version | 1 |
| 3 | 1 | type | Tip mesaj |
| 4 | 1 | sender_id | Identificatorul expeditorului |
| 5 | 1 | flags | Indicatori; trimiterea curentă folosește 0 |
| 6 | 4 | msg_id | Identificator mesaj |
| 10 | 2 | sequence | Număr de secvență |
| 12 | 2 | payload_length | Lungimea datelor în octeți |
| 14 | 4 | sender_ms | Timp local al expeditorului în ms |
| 18 | 4 | packet_crc32 | Verificarea integrității |
| 22 | 0–228 | payload | Datele efective |

Un cadru are maximum 250 de octeți; payload-ul poate avea maximum 228 de octeți. Codec-ul acceptă și payload gol. Timpul sender_ms nu este o dată calendaristică sincronizată.

## 2. Tipurile de pachete

| Cod | Tip | Rol și structură payload |
|---:|---|---|
| 1 | DATA | Octeții textului transmis; confirmat prin ACK |
| 2 | ACK | 8 octeți: ack_msg_id (4), ack_sequence (2), acked_type (1), status (1) |
| 3 | PING | 16 octeți: test_id, seq_index, token, tx_ms (4 fiecare); testarea legăturii |
| 4 | PONG | Răspuns la PING; în testele standard transmite același payload |
| 5 | HELLO | 20 octeți: name (16), channel (1), flags (1), reserved (2); descoperirea nodurilor |

Codec-ul verifică formatul general și integritatea, dar nu impune lungimi specifice fiecărui tip. Verificările individuale pentru ACK, PONG și HELLO se fac în managerul de mesagerie. Tipurile necunoscute sunt ignorate de manager.

## 3. Codificare și CRC

Funcția app_packet_encode completează antetul, copiază payload-ul, calculează CRC-32/ISO-HDLC și scrie rezultatul în antet. CRC-ul se calculează asupra cadrului integral, cu câmpul packet_crc32 setat la zero. Polinomul reflectat este 0xEDB88320, valoarea inițială și XOR-ul final sunt 0xFFFFFFFF. Vectorul ASCII 123456789 produce 0xCBF43926.

Funcția app_packet_decode verifică succesiv:

1. Pointerii și dimensiunea cadrului (22–250 octeți).
2. Valoarea magic și versiunea.
3. Concordanța dimensiunii payload-ului cu dimensiunea efectivă.
4. CRC-ul recalculat cu cei patru octeți ai câmpului CRC setați la zero.

Un cadru invalid este respins. La succes, app_packet_view_t conține antetul și un pointer către payload-ul din bufferul primit, care trebuie să rămână valid pe durata utilizării.

## 4. Confirmare și retrimitere

Identificatorul msg_id este format din epoca de pornire (16 biți superiori, menținută în NVS) și numărul de secvență (16 biți inferiori).

- DATA este introdus în coada de transmisie.
- Destinatarul deduplică și livrează doar mesajele noi.
- Destinatarul generează ACK cu msg_id și sequence ale mesajului confirmat, tip DATA și status 0. ACK are propriul identificator de cadru.
- Sursa finalizează mesajul după ack_msg_id, pentru ACK de dimensiune corectă și acked_type DATA.
- La expirarea timeout-ului, DATA este retrimis cu același msg_id și sequence.
- Implicit, CONFIG_CHAT_ACK_TIMEOUT_MS = 400 ms și CONFIG_CHAT_MAX_RETRIES = 4 încercări totale (prima trimitere și cel mult trei retrimiteri).
- După timeout-ul ultimei încercări, mesajul este marcat eșuat. Parametrii sunt configurabili, iar timpul efectiv depinde de planificarea taskurilor.

Dacă primul ACK se pierde, destinatarul primește din nou DATA cu același identificator. Îl recunoaște ca duplicat, nu îl livrează a doua oară, dar retransmite ACK.

## 5. Deduplicare

Filtrul are o singură fereastră circulară de 64 de intrări în RAM, partajată între expeditori. Cheia este perechea (sender_id, msg_id). Același msg_id de la alt sender_id nu este duplicat.

La umplerea ferestrei, inserarea unui mesaj nou înlocuiește cea mai veche intrare. Un duplicat nu modifică indexul de scriere și nu reîmprospătează poziția mesajului. După evacuare, aceeași cheie poate fi din nou considerată nouă. Filtrul nu oferă deduplicare nelimitată sau peste reporniri.

## 6. Descoperire, diagnostic și securitate

HELLO este broadcast și permite descoperirea numelui și canalului nodului. PING/PONG măsoară conectivitatea, timpul dus-întors (RTT) și pierderile.

Conform README-ului, cadrele unicast sunt criptate prin ESP-NOW CCMP cu LMK. HELLO broadcast rămâne necriptat. Cheia demonstrativă publică trebuie schimbată pentru utilizarea în afara laboratorului. CRC detectează erorile accidentale, dar nu oferă autentificare, confidențialitate sau protecție împotriva modificărilor intenționate. Deduplicarea nu reprezintă protecție completă împotriva replay-ului.

## 7. Exemple hexazecimale

Exemplele sunt calculate independent folosind layout-ul little-endian și CRC-32 din biblioteca zlib, nu capturate de pe hardware.

### DATA: textul Salut, fără terminator nul

- sender_id=1, msg_id=0x00010007, sequence=7, sender_ms=1234
- payload=5 octeți, total=27, CRC=0x891D92C4

```
5A A5 01 01 01 00 07 00 01 00 07 00 05 00 D2 04 00 00 C4 92 1D 89 53 61 6C 75 74
```

### ACK pentru DATA anterior

- sender_id=2, msg_id=0x00020009, sequence=9, sender_ms=1300
- payload=8 octeți, total=30, CRC=0x38C3BA38

```
5A A5 01 02 02 00 09 00 02 00 09 00 08 00 14 05 00 00 38 BA C3 38 07 00 01 00 07 00 01 00
```

## 8. Testare

Din rădăcina repository-ului:

```bash
pio test -e native
```

Suita existentă test/test_native_protocol/ verifică formatul, CRC-ul, dimensiunea și versiunea, separarea expeditorilor și evacuarea intrărilor. Suita test/test_native_protocol_robustness/ adaugă 18 teste pentru limite, argumente invalide, structură, CRC incremental, trunchieri, inversarea individuală a biților, payload-uri ACK/PING/PONG/HELLO și deduplicare.

Testele native nu demonstrează funcționarea radio, criptarea sau retransmiterea pe hardware. Pentru acestea se folosește procedura din [hardware_validation.md](hardware_validation.md). Rezultatele se consemnează numai după rularea efectivă.

## Referințe din repository

- [packet_codec.h](../embedded/src/protocol/include/packet_codec.h)
- [packet_codec.cpp](../embedded/src/protocol/packet_codec.cpp)
- [dedup_filter.h](../embedded/src/protocol/include/dedup_filter.h)
- [dedup_filter.cpp](../embedded/src/protocol/dedup_filter.cpp)
- [retry_manager.cpp](../embedded/src/messaging/retry_manager.cpp)
- [Kconfig.projbuild](../embedded/src/main/Kconfig.projbuild)
- [README.md](../README.md)
