# Plan de testare și cazuri de test (QA / Performance)

**Proiect:** APD 2 — Sistem de mesagerie offline între două plăci ESP32
**Autor (rol QA):** Niculae-Craciun Alexandru-Kevin
**Stare document:** plan complet; **niciun caz nu a fost executat încă** (rezultatele se înregistrează în `tests/results/`, vezi §9)

> Acest document extinde `docs/hardware_validation.md` (cazurile `HW-01..HW-06`, scrise pentru verificarea integrării și a criptării CCMP). `HW-xx` rămân valabile și se rulează ca *smoke test* la fiecare build nou. Aici adăugăm cazurile funcționale (`FT`), cazurile limită (`EC`) și cazurile de performanță (`PT`) cerute pentru rolul QA, cu criterii de trecere explicite.

## 1. Obiective

1. Verifică, cu cazuri repetabile, cerințele funcționale și nefuncționale din enunț și criteriile de acceptare **C1–C4**.
2. Măsoară latența (RTT), pierderile de pachete, retransmiterile și raza de acțiune în **cel puțin 3 scenarii fizice**.
3. Validează cazurile limită: mesaje simultane, deconectare bruscă, pachete duplicate, limita de payload, diacritice.
4. Produce date brute reproductibile (`tests/results/*.csv`) și un raport (`docs/performance_analysis.md`) în care fiecare cifră poate fi urmărită până la un fișier brut.

**Regulă de lucru (aceeași ca în `README.md`):** nu se completează niciodată rezultate estimate. Un caz neexecutat rămâne `NOT_RUN`.

## 2. Convenții

### 2.1 Identificatori

| Prefix | Semnificație |
| --- | --- |
| `HW-xx` | Smoke test de integrare (`docs/hardware_validation.md`) |
| `FT-xx` | Test funcțional |
| `EC-xx` | Caz limită / robustețe / tratarea erorilor |
| `PT-xx` | Test de performanță (măsurători) |
| `UT` | Teste unitare native existente în `test/test_native_protocol/` (nu sunt rulate de QA manual; CI le rulează) |

### 2.2 Fișa de rulare (se completează la fiecare rulare)

Pentru fiecare rulare se notează: ID caz, **hash-ul commitului** flash-uit pe ambele plăci, valorile `CONFIG_CHAT_ACK_TIMEOUT_MS` și `CONFIG_CHAT_MAX_RETRIES` folosite, canalul (`/info` → `ch=`), telefoanele (model, OS, browser), poziția plăcilor (înălțime, orientare), alimentarea (USB/powerbank), distanța, obstacolele, ora, numărul de rețele Wi-Fi vizibile în zonă și persoana care a executat testul.

Telefoanele se țin cu **Mod Avion + Wi-Fi pornit**, conectate doar la SoftAP-ul plăcii proprii (A: `APD-Node-A`, `192.168.4.1`; B: `APD-Node-B`, `192.168.5.1`).

### 2.3 Repetări

- Cazurile funcționale `FT`/`EC`: **3 repetări**; cazul trece doar dacă trece la toate trei (o eșuare izolată se raportează ca defect intermitent, nu se ignoră).
- Cazurile `PT`: un lot UI = **cel puțin 100 de mesaje acceptate**, colectate din minimum cinci burst-uri de 20. Un lot firmware = o comandă `/test 100`. Pe fiecare condiție: **3 loturi A→B** și **1 lot B→A** (verifică simetria). Total ≥ 400 de mesaje pe condiție, deci peste minimul de 100 din enunț.

### 2.4 Denumirea fișierelor brute

```
tests/results/<TEST>_<scenariu>_<distanta>_<directie>_r<rulare>_<sursa>.csv
exemple:  PT-01_los_1m_AtoB_r1_ui.csv     PT-04_outdoor_25m_BtoA_r1_fw.csv
```

`<sursa>`: `ui` = export CSV din panoul de diagnostic (DATA → ACK); `fw` = `/api/metrics.csv` sau `/test` din consola serială (PING → PONG). `<distanta>` = `1m`, `12.5m`, sau `na`. Scenarii: `los`, `1wall`, `2walls`, `outdoor`, `loss10`, `loss30`, `loss50` etc.

Scriptul `tests/tools/analyze_results.py` citește exact această convenție. Fișierele brute **nu se editează manual**; metadatele (commit, telefoane, obstacole) merg în `tests/results/hardware-validation.csv` (câmpul `notes` păstrează numele fișierului brut) sau în fișa de rulare.

## 3. Metrici și definiții

| Metrică | Definiție | Sursă |
| --- | --- | --- |
| RTT DATA→ACK | Timp de la **prima transmisie** a pachetului DATA până la primirea ACK-ului, în ms (rotunjit). Include timpul de așteptare dacă au fost retransmisii. **Nu** include latența telefon↔ESP32 (WebSocket/Wi-Fi). | `rtt_ms` din export UI |
| RTT PING→PONG | Timp de la primul PING până la PONG, inclusiv timpul de așteptare dacă se retransmite. Pentru latența fără retransmisii se folosesc rezultatele din prima încercare. | `rtt_ms` din export `fw` |
| Livrat din prima | Mesaj livrat cu `retries = 0`. | `retries` |
| Recuperat prin retry | Mesaj livrat cu `retries ≥ 1`. | `retries` |
| Eșec final | Trimitere acceptată fără ACK în fereastra de măsurare. Pentru UI se verifică în firmware dacă mesajul a rămas definitiv nelivrat. | `status` / `acked` |
| Pierdere finală % | mesaje fără ACK în fereastra de măsurare / trimiteri acceptate. Erorile locale de trimitere sunt raportate separat. | calculat |
| Rată de livrare din prima % | livrate din prima / trimiteri acceptate. Include atât pierderea DATA, cât și pierderea ACK. | calculat |
| % sub 500 ms | mesaje livrate cu RTT < 500 ms / trimiteri acceptate (eșecurile contează ca neconforme). | calculat |
| Statistici RTT | medie, deviație standard (**de populație**, /N), mediană, percentila 95 (**nearest-rank**, rang = ⌈0,95·N⌉), min, max — doar pe mesajele livrate. Raportul folosește mediana standard. UI folosește nearest-rank și pentru mediană, deci valorile pot diferi pentru un număr par de eșantioane. | calculat |

**Separarea pierderii DATA de pierderea ACK.** Expeditorul nu poate distinge cele două cazuri. Receptorul poate: `rx_duplicates` crește când a primit DATA a doua oară (ACK-ul anterior s-a pierdut sau a întârziat). De aceea, la fiecare lot `PT` se salvează `/info` de pe ambele plăci **înainte și după** lot (contoarele sunt cumulative de la pornire, deci se scade; ele se resetează la repornirea plăcii).

## 4. Instrumente de măsurare și limitările lor

| Instrument | Ce face | Limitări de care ținem cont |
| --- | --- | --- |
| Panou Diagnostic → *Test burst* (`diagnostics.js`) | Trimite 20 de mesaje de chat reale, la 120 ms interval, cu așteptare de 1500 ms per mesaj. Exportă CSV per mesaj (`seq,scenario,id,status,retries,rtt_ms,rssi,error,timestamp`). Este metrica din enunț (DATA→ACK). | Numărul (20) este setat în `app.js`, iar intervalul și timeout-ul au valori implicite în `diagnostics.js`; coloana `scenario` este mereu `default` (de aceea scenariul stă în numele fișierului). Timeout-ul UI de 1500 ms este mai mic decât timpul după care firmware-ul declară eșecul (vezi observația O-3 din `performance_analysis.md`). Exportul de sumar (`exportSummaryCsv`) nu este legat la niciun buton. RSSI este gol sau 0 când firmware-ul nu îl raportează; scriptul tratează 0 ca valoare lipsă. |
| `/test N` în consola serială sau `POST /api/test` | Burst PING→PONG la nivel de firmware; `GET /api/metrics.csv` exportă `seq,acked,rtt_ms,retries,rssi_dbm`. | Maximum **500** de eșantioane păstrate (`TEST_MAX_SAMPLES`); măsoară alt flux decât chatul (nu trece prin coada de mesaje și nu ajunge la UI). Nu se compară direct cu RTT DATA→ACK. |
| `/info` (serial) | `espnow_peers`, `encrypted`, canal, `tx_sent`, `ack1`, `retried`, `retrans`, `fail`, `rx`, `dup`. | Cumulativ de la pornire. |
| `/loss <0..100>` | Pierde la **recepție** DATA (și PING) cu probabilitatea dată, pe nodul unde este setat. ACK/PONG **nu** sunt pierdute de simulare. | Se setează pe **receptor**. Setat pe expeditor nu afectează fluxul expeditor→receptor. |
| `/dropnextack` | Receptorul omite ACK-ul pentru următorul DATA primit, o singură dată. | Doar test de mecanism, nu rezultat de rază. |

## 5. Trasabilitate (cerință → caz)

| Cerință / criteriu | Cazuri |
| --- | --- |
| §5.1 Conectivitate locală, comportament Android/iOS fără internet | FT-01, FT-02, FT-03 |
| §5.2 ESP-NOW unicast, heartbeat | FT-04, EC-08 |
| §5.3 Message ID, ACK, retry, deduplicare | FT-05, FT-06, EC-01, EC-02, EC-03, PT-05 |
| §5.4 Interfață, istoric, stări Sending/Delivered/Failed | FT-07, FT-08, FT-09 |
| §5.5 Modul de test și export metrici | FT-10, PT-01…PT-04 |
| §6 Latență < 500 ms (ACK) și RTT radio < 50 ms la < 10 m | PT-01 (criteriu P-1, P-2) |
| §6 Reconectare automată după repornire | EC-04, EC-05 |
| §6 Diacritice UTF-8, limită payload, fără buffer overflow | EC-06, EC-07 |
| **C1** ≥ 20 mesaje bidirecționale offline | FT-11 |
| **C2** Delivered și Retry→Failed la deconectare | EC-03 |
| **C3** Reluare după restart B fără resetarea lui A | EC-04 |
| **C4** Grafice latență / pierderi / rază din măsurători reale | PT-01…PT-05 + `analyze_results.py` |
| §14 Min. 3 scenarii fizice, ≥ 100 mesaje, medie/std/mediană/p95 | PT-01…PT-04 |

## 6. Cazuri funcționale (FT)

Precondiție comună: ambele plăci flash-uite cu același commit, `/info` arată `encrypted=1` pe ambele, peer-ul apare online.

| ID | Obiectiv | Pași | Rezultat așteptat (criteriu de trecere) |
| --- | --- | --- | --- |
| FT-01 | SoftAP vizibil, fără internet | Pornește A și B. Pe fiecare telefon (Mod Avion + Wi-Fi) caută rețelele. Conectează-te la SoftAP-ul propriu. | `APD-Node-A` și `APD-Node-B` apar; telefonul se conectează; `clients` din `/info` crește. |
| FT-02 | Pagina de chat se încarcă | Deschide `http://192.168.4.1/` (A) și `http://192.168.5.1/` (B). | Pagina se încarcă fără resurse externe (în DevTools / fără internet nu există cereri eșuate către alte domenii). |
| FT-03 | Comportamentul sistemului de operare fără internet | Pe Android și pe iOS: observă avertismentul „fără internet”, captive portal (`/generate_204`, `/hotspot-detect.html`, `/ncsi.txt`), dacă telefonul trece automat pe date mobile sau se deconectează. Repetă cu datele mobile oprite. | Se documentează comportamentul pe fiecare OS/browser testat. Trece dacă pagina rămâne accesibilă și conexiunea rămâne stabilă ≥ 10 min fără intervenție. Orice deconectare spontană se raportează ca defect cu OS-ul și versiunea. |
| FT-04 | Descoperire peer și indicator de stare | Pornește A, apoi B. Urmărește indicatorul de legătură din UI pe ambele telefoane. | Peer-ul apare online în ≤ 10 s pe ambele; `/peers` îl listează. |
| FT-05 | Mesaj A→B cu ID și ACK | Telefon A trimite un text unic. | Apare pe B o singură dată; pe A starea trece `Sending → Delivered`; log serial `TX id=…` și `ACK id=…` cu același ID. |
| FT-06 | Mesaj B→A | Simetric cu FT-05. | Idem, în sens invers. |
| FT-07 | Ordine cronologică și marcaj temporal | Trimite alternativ 5 mesaje A→B și B→A. | Ordinea pe ambele ecrane este cronologică; fiecare mesaj are marcaj temporal. |
| FT-08 | Istoric după reîncărcarea paginii | După FT-07, reîncarcă pagina pe ambele telefoane. | Istoricul sesiunii se reîncarcă (nu se pierd mesajele nici stările). |
| FT-09 | Starea `Failed` vizibilă | Oprește B; trimite de la A. | După epuizarea încercărilor mesajul apare `Failed` pe A (vezi EC-03 pentru timpi). |
| FT-10 | Export metrici | Rulează burst-ul din UI, apoi *Export*. Rulează `/test 100` și `GET /api/metrics.csv`. | Se obțin ambele CSV-uri cu coloanele din §2.4/§4; numărul de rânduri corespunde încercărilor exportate. |
| FT-11 | **C1** — 20 mesaje bidirecționale în timp real | Datele mobile oprite. Schimbă ≥ 20 de mesaje (10 A→B, 10 B→A, manual, texte diferite). | Toate 20 apar o singură dată la destinatar și ajung `Delivered`. |

## 7. Cazuri limită și robustețe (EC)

| ID | Scenariu | Pași | Rezultat așteptat |
| --- | --- | --- | --- |
| EC-01 | ACK pierdut → retransmisie și deduplicare | Pe B: `/dropnextack`. A trimite un mesaj. Salvează `/info` pe A și B înainte și după. | B afișează mesajul **o dată**; log B: `[DEDUP …] suppressed duplicate, re-sending ACK`; A: `Delivered` cu `retries ≥ 1`; `dup` pe B crește cu 1, `retrans` pe A crește cu ≥ 1. RTT-ul mesajului este ≥ `CONFIG_CHAT_ACK_TIMEOUT_MS`. |
| EC-02 | Pachete duplicate multiple | Pe B: `/dropnextack` de 3 ori la rând (după fiecare mesaj trimis, repetat pe 3 mesaje distincte). | Fiecare mesaj apare o singură dată pe B; `dup` crește corespunzător. |
| EC-03 | **C2** — deconectare bruscă a lui B în timpul transmisiei | Începe un burst din UI pe A. În timpul lui, scoate alimentarea lui B. Notează momentul. Apoi retrimite un mesaj de la A cât B e oprit. | Mesajele netrimise trec `Retry → Failed` (log `[EMB-2 RETRY …]` apoi `[EMB-2 FAIL …] max retries`); UI arată `Failed`. Se notează timpul de la trimitere până la `Failed` și se compară cu valoarea teoretică din `performance_analysis.md` (O-1). Nu apar mesaje duplicate pe B după repornire. |
| EC-04 | **C3** — repornire B, A nu se resetează | După EC-03, repornește B. **Nu** atinge A. Așteaptă peer online. Trimite A→B și B→A. | Peer-ul revine online (se notează timpul de revenire); mesajele curg în ambele sensuri; A nu a fost repornită. Pagina de pe telefonul B se reconectează (automat sau cu reîncărcare — se notează care). |
| EC-05 | Repornire A (inversul) | Repornește A cu B pornită. | Peer-ul revine online pe B; chat funcțional în ambele sensuri. Se verifică și ce se întâmplă cu istoricul (stocat în SPIFFS/NVS) după repornire. |
| EC-06 | Diacritice UTF-8 | Trimite `ăâîșț ĂÂÎȘȚ`, apoi un text mixt cu emoji. | Textul apare identic pe destinatar (fără `?`/mojibake); ID și ACK normale. |
| EC-07 | Limita de payload | Trimite texte ASCII de **227, 228 și 229 de octeți** și un text de 300 de octeți. Repetă cu un text de 227 de octeți în care ultimul caracter este diacritic (2 octeți în UTF-8), ca limita să cadă în mijlocul unui caracter. | Utilizabil: 228 octeți (250 − antet de 22 octeți). 227 și 228: livrate integral. 229 și 300: respinse cu o eroare clară **sau** trunchiate în mod documentat; în niciun caz placa nu se repornește și nu apar caractere UTF-8 invalide. Se notează comportamentul real. |
| EC-08 | Heartbeat / pierderea peer-ului | Scoate B din alimentare și cronometrează până când A marchează peer-ul offline. | Peer-ul devine offline; valoarea observată se compară cu `PEER_OFFLINE_MS` din cod (6,5 s). |
| EC-09 | Mesaje simultane | Pe ambele telefoane, trimite în același moment (în ≤ 1 s) câte 10 mesaje. | Toate 20 ajung o singură dată; fără blocaje; toate `Delivered`. Se notează orice reordonare. |
| EC-10 | Coadă plină | De pe A, trimite rapid 40+ de mesaje (peste capacitatea cozii de 32) cât B e pornit, apoi repetă cu B oprit. | Comportament definit: fie toate procesate, fie respingere clară a surplusului. Fără repornire, fără pierdere silențioasă (fiecare mesaj ajunge `Delivered` sau `Failed`). Se notează câte mesaje au fost acceptate. |
| EC-11 | Mesaj trimis cât peer-ul este oprit, apoi pornit | A trimite 1 mesaj cât B e oprit. Pornește B imediat după. | Documentat: mesajul ajunge `Failed` (nu există store-and-forward în MVP) sau este livrat dacă B revine în fereastra de retry. Se notează rezultatul și durata. |
| EC-12 | Intrări malformate | Trimite mesaj gol, doar spații, `<b>x</b>`, `<script>alert(1)</script>`, 200 de caractere `A`. | Mesajul gol/spații nu este trimis sau este tratat clar; caracterele HTML apar ca text, nu sunt interpretate (fără injecție în pagina destinatarului). |
| EC-13 | Pagină închisă / telefon în fundal | Închide tab-ul pe B în timp ce A trimite 5 mesaje; redeschide. | Mesajele primite cât timp pagina a fost închisă apar în istoric la redeschidere. |
| EC-14 | Rulare prelungită (soak) | Cele două plăci stau 30 de minute cu 1 mesaj la 10 s, de la A. | Fără repornire neașteptată, fără creștere a `fail`, istoricul rămâne coerent (capacitate istoric = 80 de mesaje: se verifică și comportamentul la depășire). |

## 8. Cazuri de performanță (PT)

Toate rulările `PT` se fac cu aceeași orientare a plăcilor și a antenelor pe tot parcursul unei serii, **fără** `/loss` activ (`/info` → `sim_loss_pct = 0`), cu `CONFIG_CHAT_ACK_TIMEOUT_MS` și `CONFIG_CHAT_MAX_RETRIES` la valorile implicite (400 ms / 4), notate în fișa de rulare. Se măsoară mai întâi cu lotul de burst-uri din UI (sursa `ui`), apoi cu `/test 100` pe serial (sursa `fw`), în aceeași poziție.

| ID | Scenariu fizic | Distanțe | Ce se măsoară | Note |
| --- | --- | --- | --- | --- |
| PT-01 | **S1 — aceeași încăpere, vizibilitate directă** | 1–2 m (se notează distanța exactă) | RTT DATA→ACK și PING→PONG, livrare din prima, RSSI | Referința. Aici se verifică **P-1** (ACK < 500 ms) și **P-2** (RTT radio < 50 ms). Pe această condiție se fac 3 loturi A→B + 1 B→A, nu doar unul. |
| PT-02 | S1 — distanță medie | 10 m și 15 m, vizibilitate directă (coridor sau exterior) | Idem | Acoperă „distanța medie 10–15 m” din §14. |
| PT-03 | **S2 — pereți interiori** | 1 perete, apoi 2 pereți (se notează tipul peretelui: gips-carton / zidărie / beton) | Idem | Se notează distanța în linie dreaptă și materialele. |
| PT-04 | **S3 — spațiu deschis, distanțe crescătoare** | 1, 5, 10, 15, 20, 25, 30, 40, 50 m, apoi din 25 în 25 m | Idem, plus RSSI | Se oprește după **două distanțe consecutive** cu pierdere finală > 50 %. Se notează: *limita de fiabilitate* (cea mai mare distanță cu pierdere finală ≤ 1 %) și *limita de conectivitate* (cea mai mare distanță la care peer-ul rămâne online). Distanțele 10, 25 și 50 m sunt obligatorii (§14). |
| PT-05 | Fiabilitatea ARQ/Retry sub pierderi **controlate** (nu este test de rază) | La 1–2 m: `/loss 0, 10, 30, 50` setat pe **receptor** | Rata de livrare din prima, recuperare prin retry, eșec final, creșterea RTT | Comparație cu modelul teoretic din `performance_analysis.md` §6. Pentru B→A se setează `/loss` pe A. |
| PT-06 *(opțional)* | Sensibilitate la orientare și la corp uman | 5 m, antena orientată spre / în sens opus; telefonul ținut în mână vs. pe masă | RTT, RSSI, livrare | Doar dacă timpul permite; se raportează ca observație. |

**Procedură pentru un lot de măsurare (PT-01…PT-04):**

1. Fixează plăcile la distanță și notează fișa de rulare (§2.2). Verifică `sim_loss_pct = 0` și `encrypted=1`.
2. Salvează `/info` de pe ambele plăci (**înainte**).
3. Pe telefonul expeditorului: Diagnostic → *Test burst* → așteaptă finalizarea → *Export*. Exportă după fiecare burst, înainte de următorul. Repetă până ai minimum 100 de trimiteri acceptate. Salvează fiecare CSV separat, cu un număr `r` unic în condiția și direcția respectivă, și notează în fișa de rulare ce fișiere formează lotul.
4. Pe serialul expeditorului: `/test 100`; la final `GET /api/metrics.csv` (sau copiază rezultatul din consolă) → fișier cu sursa `fw`.
5. Salvează `/info` pe ambele plăci (**după**).
6. Repetă pașii 3–5 pentru încă două loturi A→B și un lot B→A.
7. Rulează `python tests/tools/analyze_results.py`, verifică avertismentele (ex.: condiție și direcție cu < 100 de trimiteri acceptate) și comite fișierele brute **împreună cu** fișa de rulare.

## 9. Unde se înregistrează rezultatele

| Ce | Unde |
| --- | --- |
| Date brute de măsurare (PT) | `tests/results/<TEST>_…_<sursa>.csv` (§2.4) |
| Sumar pe rulare, cazuri `HW-xx` | `tests/results/hardware-validation.csv` (schema existentă; `NOT_RUN` până la execuție) |
| Rezultate FT/EC (pass/fail pe fiecare repetare) | `tests/results/functional-results.csv` (șablon, toate rândurile `NOT_RUN`) |
| Valori derivate (sumar pe condiție, grafice) | `tests/results/derived/` (generate de `tests/tools/analyze_results.py`) |
| Interpretare și concluzii | `docs/performance_analysis.md` |

## 10. Raportarea defectelor

Fiecare defect găsit devine un Issue GitHub cu: ID-ul cazului, commitul, plăcile și telefoanele, pașii exacți, rezultatul observat vs. așteptat, fragment din log-ul serial și, la defecte intermitente, în câte din cele 3 repetări a apărut. Se asignează după modul afectat: radio (EMB-1), coadă/retry (EMB-2), server/WebSocket (EMB-3), UI (WEB-1/WEB-2), pachet/dedup (PROT).

## 11. Riscuri de măsurare

- **Interferența Wi-Fi** din clădire/exterior variază în timp; se notează numărul de rețele vizibile și ora, iar măsurătorile pentru aceeași serie se fac cât mai apropiate în timp.
- **Un singur canal (6)** pentru SoftAP și ESP-NOW: telefoanele conectate și traficul web pot concura cu ESP-NOW pe același canal. RTT-ul din UI poate fi mai mare decât cel PING→PONG din acest motiv; diferența se raportează, nu se „corectează”.
- **Dimensiunea eșantionului:** 100 de mesaje dau o precizie limitată pentru percentila 95 (la N = 100, p95 este chiar al 95-lea cel mai mic RTT). De aceea se rulează 3 loturi și se raportează atât pe lot, cât și agregat.
- **Mediu fizic nereproductibil** (obstacole, persoane în mișcare): se descrie în fișa de rulare, ca alt membru al echipei să poată repeta măsurătoarea.
