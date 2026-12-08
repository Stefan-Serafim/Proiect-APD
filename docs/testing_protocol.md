# Protocol de laborator și teren · ESP32 Offline Messenger

[Plan PM](management/sprint_reports.md) · [Cazuri QA](test_cases.md) · [Verificări hardware](hardware_validation.md) · [Raport QA](performance_analysis.md)

Scopul este să măsurăm cât durează confirmarea, câte mesaje se recuperează prin retransmitere și până unde legătura rămâne fiabilă. PM fixează traseul și condițiile. QA operează emițătorul, un al doilea operator verifică receptorul, iar TL confirmă configurația.

## Pregătirea sesiunii

1. Notați commitul ambelor plăci, configurația radio, canalul comun, timeout-ul ACK și limita de retry. Verificați alimentarea, spațiul de stocare și exportul unei serii scurte. Separați această probă de măsurători.
2. Puneți telefoanele în mod avion, reactivați doar Wi-Fi și conectați fiecare telefon la SoftAP-ul propriu. Verificați paginile 192.168.4.1 și 192.168.5.1. Rulați HW-01–06 pentru buildul ales.
3. Marcați pozițiile cu ruletă sau telemetru. Păstrați orientarea, înălțimea, dimensiunea mesajului și intervalul constante. Propunere inițială pentru teren — 1,2 m deasupra solului și 1 s între mesaje. Notați valorile efective și orice obstacol mobil.
4. Folosiți mesaje de test fără date personale. Notați ora locală cu fus, ID-ul sesiunii și timpul de la pornire separat pentru fiecare placă. Nu scădeți timpi de pe ceasuri diferite.

## Matricea de testare

| Caz | Condiție | Măsurare |
|---|---|---|
| PT-01 | Aceeași încăpere, vizibilitate directă, 1–2 m | Referință RTT și confirmare în browser |
| PT-02 | Vizibilitate directă la 10 și 15 m | Efectul distanței față de referință |
| PT-03 | Un perete, apoi doi | Notați materialul, grosimea dacă se cunoaște și distanța. Repetați fără obstacol la aceeași distanță când este posibil |
| PT-04 | Exterior la 1, 5, 10, 15, 20, 25, 30, 40, 50 m, apoi pași de 25 m | RSSI, RTT, pierdere finală și stare peer. Includeți 75 și 100 m dacă regula de oprire permite |
| PT-05 | La 1–2 m, pierdere injectată pe receptor de 0, 10, 30 și 50% | Comparați retransmiterile și duplicatele. Restabiliți 0% și verificați înainte de testele fizice |

Pentru fiecare condiție și sursă, colectați **3 loturi A→B și 1 lot B→A**, fiecare cu minimum 100 de trimiteri acceptate. În UI salvați fiecare serie de 20 imediat, cu număr de rulare distinct. Grupați seriile în fișă până atingeți 100. Pentru firmware folosiți `/test 100`. Păstrați separat DATA→ACK și PING→PONG. Înregistrați loturile incomplete și repetați-le.

La PT-04 opriți avansul după două distanțe consecutive cu peste 50% eșec final. Raportați separat pe sens cea mai mare distanță testată cu cel mult 1% eșec final și ultima poziție cu peer online. Dacă traseul se termină mai devreme, indicați limita traseului. Nu extrapolați între poziții.

## Execuție și control

1. Deschideți o fișă pentru fiecare lot. Salvați starea `/info` pe ambele noduri înainte și după. Fotografiați poziția, fără persoane identificabile.
2. Porniți seria fără a muta plăcile. Așteptați starea finală a fiecărui ID. Exportați diagnosticul detaliat de la expeditor și istoricul receptorului înainte de următoarea serie. Păstrați fișierele originale.
3. Verificați numărul de rânduri, ID-urile, erorile locale și resetările. La schimbarea configurației deschideți o sesiune nouă. Mutați probele incomplete într-un director separat de loturile validate și notați motivul.
4. Comparați ID-urile în cadrul aceleiași sesiuni și direcții. Un ACK absent poate însemna și pierderea confirmării. Verificați recepția și diferența contoarelor de duplicate înainte de a interpreta rezultatul.

**C1–C3.** Repetați de trei ori. Schimbați minimum 20 de mesaje alternativ, inclusiv diacritice. Urmăriți ID și Delivered. Întrerupeți alimentarea lui B în timpul transmisiei, observați Retry și Failed sau livrarea la revenire. Reporniți doar B, verificați reluarea automată, istoricul și o singură afișare pentru fiecare ID. Notați PASS numai dacă toate repetările satisfac criteriul. Documentați orice abatere.

## Fișa A · condiții și trasabilitate

Copiați tabelul pentru fiecare lot. Folosiți „necunoscut” pentru informații nerecuperabile.

| Câmp | De completat |
|---|---|
| Sesiune, caz, lot, operatori, început și sfârșit cu fus | |
| Locație, vreme, distanță și instrument, pereți, rețele vizibile | |
| Plăci, alimentare, înălțime și orientare | |
| Telefoane, OS, browser, verificare offline | |
| Commit A/B, canal, timeout, retry maxim, pierdere injectată | |
| Sens, sursă, octeți, interval, ID-uri și fișiere brute | |
| Contoare înainte/după, întreruperi, fotografii | |

## Fișa B · rezultate și decizie

| Lot | Acceptate | Erori locale | Prima încercare | Recuperate | Fără ACK | Duplicate afișate | RTT medie / σ / mediană / p95 (ms) | RSSI (dBm) |
|---|---:|---:|---:|---:|---:|---:|---|---|
| | | | | | | | | |

| Caz și repetare | Rezultat așteptat | Observat | PASS / FAIL / INCOMPLET / NOT_RUN | Dovadă | Responsabil și retestare |
|---|---|---|---|---|---|
| | | | | | |

**Fișă recuperată · 08.12.2026 · PT-04 parțial.** Cetățuia Brașov, zăpadă, B→A, scenariu exportat `default`. 75 recepții distincte, RSSI mediu −75,69 dBm. Marcajul de 75 m apare pe A. Cel de 100 m apare numai pe B. Numărul trimiterilor, configurația exactă și RTT sunt necunoscute. Verdict INCOMPLET pentru C4. PM și QA repetă cu exporturi pereche. [Date și interpretare](management/sprint_reports.md).

## Fișa C · importul unui jurnal consolidat

Pentru [messages.csv](model/messages.csv), rulați din rădăcina proiectului

```sh
python scripts/plot_metrics.py docs/model/messages.csv --out build/messages
```

Scriptul citește scenariul, distanța în metri, numărul de ordine, confirmarea (0 sau 1), numărul de retransmisii și RTT în ms. Fiecare combinație scenariu–distanță–număr trebuie să fie unică. Exportați separat sesiunile în care numerotarea reîncepe. Lăsați RTT gol la eșec. Coloanele fără antet sunt ignorate, iar raportul numără valorile găsite în ele.

Rezultatul include [fișa completată pentru 20 de condiții](model/analysis/README.md), două tabele CSV și opt grafice pentru fiecare mediu. Comparația cu setul de referință folosește toate cele șase câmpuri, independent de ordinea rândurilor. Când valorile coincid, păstrați o singură copie în calcule. Pentru trasabilitatea unei sesiuni fizice, atașați fișa A și exporturile originale.

## Calcul și reproducere

Din trimiterile încercate scădem erorile locale pentru a obține N acceptate. Împărțim fiecare categorie la N și înmulțim cu 100. Prima încercare, recuperările prin retry și eșecurile finale trebuie să însumeze N înainte de rotunjire. Dacă N este zero, procentele rămân necompletate. Numărul retransmiterilor livrate însumează retry-urile mesajelor confirmate.

Pentru RTT folosim doar confirmările. Raportăm media, deviația standard de populație, mediana și valoarea ordonată de rang ⌈0,95 × n⌉. Separăm prima încercare de rezultatul care include așteptarea retransmisiilor. Sub 10 m cu vizibilitate directă verificăm RTT radio sub 50 ms și timpul de la apăsare la confirmarea vizibilă sub 500 ms. Pentru ultimul folosim marcaje pe același telefon sau numărăm cadrele unei filmări cu frecvență cunoscută. RTT din exportul UI acoperă doar segmentul radio.

Din rădăcina proiectului, cu Python 3.9+ și fără instalări suplimentare, rulați

```sh
python scripts/plot_metrics.py
python scripts/plot_metrics.py tests/results --out build/sender
python -m unittest discover -s tests -p test_plot_metrics.py
```

Prima comandă reproduce `receiver.csv`, `signal.svg` și `field_dashboard.svg` în `build/metrics`. Panoul dedicat capturii din 8 decembrie include histograma, boxplotul și marcajele din chat. Scriptul acceptă și calea exportului recuperat de diagnostic simplu. Nu combinați cele două copii ale acelorași recepții.

A doua comandă se folosește după colectarea loturilor. Puneți într-un director doar seriile validate ale aceleiași configurații. Numiți exporturile după convenția QA, de exemplu `PT-04_outdoor_25m_BtoA_r1_ui.csv` sau `PT-01_los_1m_AtoB_r2_fw.csv`. Păstrați receptorul separat. Scriptul ignoră numele neconforme și semnalează lipsa loturilor. Reunește observațiile pe caz, scenariu, sens, sursă și distanță în `conditions.csv`. Graficele SVG folosesc distanța pe orizontală. Loturile cu distanța `na` apar doar în tabel. Folosiți un director de ieșire nou la fiecare campanie și verificați numărul de probe înainte de raportare.
