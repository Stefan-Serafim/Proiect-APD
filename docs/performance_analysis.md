# Raport de analiză a performanței

**Proiect:** APD 2 — Mesagerie offline între două plăci ESP32
**Autor (rol QA):** Niculae-Craciun Alexandru-Kevin
**Planul de testare:** [`docs/test_cases.md`](test_cases.md)

> **Stare: măsurătorile NU au fost executate.** Toate tabelele de rezultate din §5 și §7 sunt goale intenționat (`NOT_RUN`), conform regulii din `README.md`: nu se completează valori estimate. Secțiunile §2, §4, §6 și §8 sunt deja valabile (metodologie, observații din cod, model teoretic, limitări). Secțiunea §4 provine din **citirea codului sursă** din arhiva proiectului la momentul analizei; nu am compilat și nu am rulat firmware-ul, iar fiecare observație trebuie confirmată pe hardware (cazul de test care o verifică este indicat).

## 1. Rezumat

*(Se completează după măsurători: 3–5 propoziții cu rezultatul pentru latență la < 10 m, raza de fiabilitate în cele 3 scenarii, comportamentul retry/dedup și starea criteriilor C1–C4.)*

## 2. Metodologie

- Metrici, definiții și instrumente: [`test_cases.md`](test_cases.md) §3–§4.
- **RTT principal** = DATA→ACK, măsurat de firmware de la prima transmisie (export UI). **RTT secundar** = PING→PONG (`/test`, export `fw`). Cele două nu se amestecă în aceleași tabele.
- Statistici: medie, deviație standard de populație, mediană, percentila 95 nearest-rank, doar pe mesaje livrate; pe lângă ele, mediana și p95 pe mesajele livrate **din prima încercare** (vezi O-7).
- Eșantion: pe fiecare condiție, 3 loturi A→B + 1 lot B→A, câte 100 de mesaje (≥ 400 pe condiție). Scriptul raportează pe fișier și agregat pe condiție, direcție și sursă. Fișa de rulare grupează exporturile UI în loturi.
- Calculul se face exclusiv cu `tests/tools/analyze_results.py`, din fișierele brute `tests/results/*.csv`. Graficele se generează în `tests/results/derived/`.

## 3. Mediu experimental

*(De completat; o linie pe serie de măsurători.)*

| Serie | Data / ora | Commit | Plăci | Telefoane (model, OS, browser) | Canal | `ACK_TIMEOUT_MS` / `MAX_RETRIES` | Locație și obstacole | Rețele Wi-Fi vizibile |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| — | — | — | — | — | — | — | — | — |

## 4. Observații din analiza codului (de confirmat pe hardware)

Referințe la fișierele din arhivă. Numerele de linie sunt orientative.

| ID | Observație | Dovadă în cod | Implicație pentru măsurători | Se verifică în |
| --- | --- | --- | --- | --- |
| O-1 | `CONFIG_CHAT_MAX_RETRIES = 4` funcționează ca **număr maxim de transmisii totale** (1 inițială + 3 retransmisii), nu ca 4 reîncercări. Mesajul este declarat `Failed` când `attempts ≥ max_retries` și au trecut ≥ 400 ms de la ultima transmisie, deci la ≈ 1,6 s după prima transmisie (+ jitter de ~20 ms pe pas, din ciclul de 20 ms al task-ului de retry). Logul afișează `attempt n/4`. | `retry_manager.cpp` (ciclul de retry, condiția `attempts >= max_retries`); `message_queue.cpp` (`mark_tx_attempt` incrementează `attempts` și la prima transmisie; `retries = attempts − 1`) | Enunțul vorbește despre „N_max reîncercări”. Valoarea din Kconfig trebuie documentată corect (sau redenumită) ca raportul să nu spună „4 retry-uri” când sunt 3. Timpul teoretic până la `Failed` este ≈ 1,6 s. | EC-03 |
| O-2 | La prima pierdere, RTT-ul mesajului crește cu cel puțin timeout-ul de 400 ms. Deci, dacă un mesaj necesită retransmisie, **ACK-ul nu poate veni sub 500 ms decât dacă RTT-ul radio este sub ~100 ms** (400 ms + RTT). Distribuția RTT este de așteptat să fie **multimodală** (grup la câteva ms, apoi grupuri la ~400, ~800, ~1200 ms). | `CONFIG_CHAT_ACK_TIMEOUT_MS = 400` (`Kconfig.projbuild`) | Media și deviația standard descriu prost o distribuție multimodală; raportul trebuie să arate histograma/boxplot-ul și mediana/p95 pe mesajele livrate din prima. Cerința „< 500 ms” se verifică ca % de mesaje (criteriul P-1), nu doar ca medie. | PT-01, PT-05 |
| O-3 | Timeout-ul de așteptare al UI (1500 ms) este cu ~100 ms mai mic decât momentul în care firmware-ul declară `Failed` (≈ 1,6 s). Un mesaj livrat între 1500 ms și 1600 ms ar apărea `failed` în CSV-ul UI și `Delivered` în firmware. Impact estimat mic (a 4-a transmisie pleacă la ≈ 1,2 s, deci ACK-ul ar veni de regulă înainte de 1,5 s), dar nenul. Dacă trimiterea eșuează local (WebSocket închis), rândul are `error = "Send failed"` și nu este pierdere radio. | `diagnostics.js` (`runBurst`: `timeoutMs = 1500`, ramura `!res.ok`); `app.js` apelează `runBurst({ count })` fără alți parametri | `analyze_results.py` raportează separat `ui_send_errors` și le exclude din numitorul ratelor de livrare. Pentru UI, eșecul înseamnă lipsa ACK-ului în fereastra de măsurare. La discrepanțe, se compară cu contoarele `fail` din `/info`. Se poate cere WEB-2 să expună `timeoutMs` ≥ 2000 ms și un câmp pentru scenariu. | PT-01…PT-04 |
| O-4 | Motorul de retry este **stop-and-wait cu coadă FIFO**: la un moment dat se transmite/așteaptă doar cel mai vechi mesaj din coadă. Un mesaj către un peer oprit blochează mesajele următoare ≈ 1,6 s fiecare (10 mesaje în coadă ⇒ ≈ 16 s până la ultimul `Failed`). Capacitatea cozii este 32, a istoricului 80. Debitul maxim este ≈ 1 mesaj / RTT. | `message_queue.cpp` (`get_next_tx` alege cel mai vechi `msg_id`); `message_queue.h` (`MSG_QUEUE_CAPACITY 32`, `MSG_HISTORY_CAPACITY 80`) | Burst-ul UI așteaptă ACK-ul fiecărui mesaj înainte de următorul, deci nu încarcă coada și nu măsoară comportamentul sub încărcare; acesta este verificat explicit de EC-09…EC-11. | EC-03, EC-09, EC-10, EC-11 |
| O-5 | Payload-ul util este **228 de octeți**, nu 250: antetul pachetului ocupă 22 de octeți (magic 2, versiune 1, tip 1, sender 1, flags 1, msg_id 4, secvență 2, lungime 2, sender_ms 4, CRC32 4), iar `APP_MAX_PAYLOAD = 250 − sizeof(header)`. Cei 250 de octeți din enunț sunt limita cadrului ESP-NOW. | `packet_codec.h` | Limita testată în EC-07 este 227/228/229 de octeți, nu 249/250/251. Un text care depășește 228 de octeți trebuie respins sau trunchiat explicit; trunchierea în mijlocul unui caracter UTF-8 multi-octet ar produce text invalid. | EC-06, EC-07 |
| O-6 | `/loss N` simulează pierdere **numai la recepție** și numai pentru pachete **DATA** și **PING**; ACK și PONG nu sunt afectate. Se setează pe **receptorul** fluxului testat. `/dropnextack` omite ACK-ul pentru următorul DATA acceptat, o singură dată. `/test` păstrează maximum 500 de eșantioane. | `retry_manager.cpp` (ramurile `MSG_TYPE_DATA` și `MSG_TYPE_PING`; `s_drop_next_ack`); `TEST_MAX_SAMPLES 500` | Modelul din §6 se aplică exact acestei semantici. Rezultatele cu `/loss` caracterizează mecanismul ARQ, **nu** raza radio. | PT-05, EC-01, EC-02 |
| O-7 | `rtt_ms` pentru DATA se măsoară de la **prima** transmisie până la ACK, deci pentru un mesaj retransmis include timpul de așteptare al timeout-urilor. Media RTT pe toate mesajele livrate amestecă deci latența radio cu penalizarea de retransmisie. | `message_queue.cpp` (`complete_ack`: `diff = now − first_tx_us`) | Se raportează două serii: toate mesajele livrate și doar cele livrate din prima (`*_first_try_ms`). Latența radio se caracterizează pe a doua serie. | PT-01…PT-04 |
| O-8 | Testele unitare native existente acoperă codec-ul și deduplicarea (round-trip, payload corupt, dimensiune/versiune invalide, dedup pe `sender_id`, evacuarea celei mai vechi intrări). **Nu** există acoperire automată pentru logica de coadă/retry (depinde de FreeRTOS și de radio), deci aceasta este acoperită doar de cazurile EC rulate pe hardware. | `test/test_native_protocol/test_main.cpp` | Cazurile EC-01…EC-05 sunt singura verificare a ARQ-ului; nu se pot omite. | EC-01…EC-05 |

## 5. Rezultate

*(Toate celulele se completează exclusiv din `tests/results/derived/summary_by_condition.csv`, generat de `analyze_results.py`. Rămân `—` până la execuție.)*

### 5.1 Latență DATA→ACK (sursa `ui`)

| Scenariu | Distanță | Direcție | Loturi | Mesaje | Medie (ms) | Dev. std. (ms) | Mediană (ms) | p95 (ms) | Mediană prima încercare (ms) | % sub 500 ms | RSSI mediu (dBm) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| S1 LoS | 1–2 m | A→B | — | — | — | — | — | — | — | — | — |
| S1 LoS | 1–2 m | B→A | — | — | — | — | — | — | — | — | — |
| S1 LoS | 10 m | A→B | — | — | — | — | — | — | — | — | — |
| S1 LoS | 15 m | A→B | — | — | — | — | — | — | — | — | — |
| S2 1 perete | — | A→B | — | — | — | — | — | — | — | — | — |
| S2 2 pereți | — | A→B | — | — | — | — | — | — | — | — | — |
| S3 exterior | 25 m | A→B | — | — | — | — | — | — | — | — | — |
| S3 exterior | 50 m | A→B | — | — | — | — | — | — | — | — | — |

### 5.2 Livrare, retry și pierderi (sursa `ui`)

| Scenariu | Distanță | Trimise | Livrate din prima (%) | Recuperate prin retry (%) | Eșec final (%) | Retransmisii la mesaje livrate | `ui_send_errors` | `dup` pe receptor (Δ) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| — | — | — | — | — | — | — | — | — |

Pentru retransmisiile totale, inclusiv ale mesajelor eșuate, se folosește diferența contorului `retrans` de la expeditor, salvat înainte și după lot.

### 5.3 Raza de acțiune

| Scenariu | Limita de fiabilitate (pierdere finală ≤ 1 %) | Limita de conectivitate (peer online) | Observații (obstacole, interferență) |
| --- | --- | --- | --- |
| S1 încăpere | — | — | — |
| S2 pereți | — | — | — |
| S3 exterior | — | — | — |

### 5.4 RTT radio PING→PONG (sursa `fw`)

| Scenariu | Distanță | Eșantioane | Medie (ms) | Mediană (ms) | p95 (ms) | Pierdere (%) |
| --- | --- | --- | --- | --- | --- | --- |
| — | — | — | — | — | — | — |

Diferența dintre RTT-ul PING→PONG și cel DATA→ACK, la aceeași distanță, se raportează aici: *(de completat; se interpretează prin traseul diferit — coadă de aplicație, criptare CCMP, canal partajat cu SoftAP — fără a „corecta” valorile).*

### 5.5 Fiabilitatea ARQ sub pierderi controlate (PT-05)

Valorile „așteptat” sunt calculate în §6 (ipoteză, nu rezultat). Valorile „observat” rămân goale până la măsurare.

| `/loss` pe receptor | Livrat din prima — așteptat | observat | Eșec final — așteptat | observat | Retransmisii / mesaj — așteptat | observat | RTT mediu (ms) observat |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0 % | 100 % | — | 0 % | — | 0 | — | — |
| 10 % | 90 % | — | 0,01 % | — | 0,111 | — | — |
| 30 % | 70 % | — | 0,81 % | — | 0,417 | — | — |
| 50 % | 50 % | — | 6,25 % | — | 0,875 | — | — |

### 5.6 Robustețe (cazuri EC)

| Caz | Rezultat | Măsurat | Valoare de referință din cod |
| --- | --- | --- | --- |
| EC-01 ACK pierdut + dedup | NOT_RUN | — | mesaj afișat o dată; `dup` +1 |
| EC-03 (C2) timp până la `Failed` | NOT_RUN | — s | ≈ 1,6 s (O-1) |
| EC-04 (C3) timp de revenire a peer-ului după repornire | NOT_RUN | — s | `PEER_OFFLINE_MS = 6,5 s` este pragul de declarare offline |
| EC-07 comportament la 229 de octeți | NOT_RUN | — | 228 de octeți utili (O-5) |

### 5.7 Grafice

*(Se adaugă după rulare, cu trimitere la fișierele din `tests/results/derived/`: RTT vs. distanță, rezultatul livrării vs. distanță, RSSI vs. distanță, histograma RTT pentru PT-01.)*

## 6. Model teoretic pentru PT-05 (ipoteză de lucru)

Ipoteze: pierderea provine doar din `/loss p` setat pe receptor (O-6), fiecare transmisie DATA se pierde independent cu probabilitatea `p`, ACK-ul nu se pierde, pierderea radio reală este neglijabilă, iar expeditorul face cel mult 4 transmisii (O-1).

- Livrat din prima: `1 − p`
- Eșec final: `p⁴`
- Retransmisii medii pe mesaj: `p + p² + p³`
- Fiecare retransmisie adaugă ≈ 400 ms la RTT (timeout-ul), deci RTT ≈ RTT_radio + 400 ms · (număr de retransmisii).

| p | `1 − p` | `p⁴` | `p + p² + p³` |
| --- | --- | --- | --- |
| 0,10 | 0,90 | 0,0001 | 0,111 |
| 0,30 | 0,70 | 0,0081 | 0,417 |
| 0,50 | 0,50 | 0,0625 | 0,875 |

La 100 de mesaje, eșecul final așteptat la `p = 0,3` este sub 1 mesaj (0,81), deci valoarea observată va fi 0 sau 1–2 mesaje, iar diferența față de model nu este semnificativă statistic la un singur lot; de aceea se agregă cele 3 loturi. Dacă `/loss` este setat pe ambele noduri, probabilitatea de succes per transmisie nu mai este `1 − p` pentru fluxul bidirecțional și modelul trebuie reformulat. Abaterile mari față de model se discută ca posibile erori de implementare sau ipoteze încălcate, nu se „potrivesc” cu modelul.

## 7. Verificarea criteriilor de acceptare

| Criteriu | Cum se demonstrează | Cazuri | Stare | Dovadă |
| --- | --- | --- | --- | --- |
| C1 — operare 100 % offline, ≥ 20 de mesaje bidirecționale | Mod Avion + Wi-Fi; 20 de mesaje livrate | FT-11 | NOT_RUN | — |
| C2 — `Delivered` și tranziția `Retry → Failed` la oprirea plăcii B | Demonstrație live + loguri | EC-03, FT-09 | NOT_RUN | — |
| C3 — reluare după repornirea lui B, fără resetarea lui A | Demonstrație live | EC-04 | NOT_RUN | — |
| C4 — grafice de latență, pierderi și rază din măsurători reale | `analyze_results.py` pe date brute | PT-01…PT-05 | NOT_RUN | — |
| P-1 — ACK < 500 ms la < 10 m, vizibilitate directă | % de mesaje cu RTT DATA→ACK < 500 ms (prag de trecere de stabilit cu echipa; cerința nu specifică un procent) | PT-01 | NOT_RUN | — |
| P-2 — RTT radio ESP-NOW < 50 ms la < 10 m | RTT PING→PONG (`fw`), mediană și p95 din prima încercare | PT-01, PT-02 | NOT_RUN | — |
| §14 — ≥ 100 de mesaje/condiție, medie, std., mediană, p95, ≥ 3 scenarii | Tabele §5.1–§5.3 | PT-01…PT-04 | NOT_RUN | — |

**Notă despre P-1:** enunțul cere „sub 500 ms” fără a spune dacă este medie, maxim sau procent. Propunere de definiție pentru discuție cu PM și coordonatorul: *p95 al RTT-ului DATA→ACK sub 500 ms*, raportat împreună cu procentul exact de mesaje sub prag. Ținând cont de O-2, un mesaj care necesită retransmisie are cel puțin ~400 ms în plus.

## 8. Limitări și amenințări la validitate

- Observațiile din §4 provin din citirea codului, nu din execuție; unele pot fi infirmate de comportamentul real.
- Canal radio partajat (SoftAP + ESP-NOW pe canalul 6) și interferență externă variabilă; măsurătorile nu sunt reproductibile la nivel de milisecundă între sesiuni.
- 100 de mesaje per lot dau o estimare grosieră pentru p95 și pentru pierderi sub 1 %; concluziile despre pierderi mici se bazează pe lotul agregat și se exprimă cu rezerve.
- RSSI-ul nu este o măsură calibrată între plăci/orientări diferite; se folosește pentru tendință (scădere cu distanța), nu ca valoare absolută.
- Distanța se măsoară cu ruleta sau cu o aplicație de telefon, cu precizie limitată; se notează metoda.
- Setările `/loss` și `/dropnextack` sunt simulări software și nu înlocuiesc comportamentul unui canal real cu pierderi în rafală.

## 9. Reproducere

```bash
# după ce fișierele brute sunt în tests/results/ (convenția din test_cases.md §2.4)
pip install matplotlib
python tests/tools/analyze_results.py                 # ambele surse
python tests/tools/analyze_results.py --source ui     # doar DATA->ACK
python tests/tools/analyze_results.py --no-plots      # fără grafice
```

Ieșiri: `tests/results/derived/summary_per_run.csv`, `summary_by_condition.csv`, `summary_by_condition.md` și graficele `PT-xx_<scenariu>_<directie>_<sursa>.png`. Scriptul nu inventează date: fără fișiere brute, se oprește cu un mesaj.
