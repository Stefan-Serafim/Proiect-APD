# ESP32 Offline Messenger · plan și rapoarte de sprint

**Responsabil PM** · [alEXTREME6](https://github.com/alEXTREME6) · Situația la 8 decembrie 2026

[Protocol și fișe](../testing_protocol.md) · [Testare #6](https://github.com/Stefan-Serafim/Proiect-APD/issues/6) · [Analiză Python](../../scripts/plot_metrics.py)

Obiectivul demonstrației este schimbul de mesaje între două telefoane fără internet, fiecare conectat la placa proprie. Echipa trebuie să arate ce vede utilizatorul când un mesaj ajunge, când confirmarea întârzie și când placa parteneră repornește.

## Sprint 1 · organizare și arhitectură · 11 octombrie 2026

La întâlnirea fizică am împărțit dezvoltarea între WEB, EMB și PROT. TL coordonează interfețele dintre module, DevOps susține integrarea în repository, iar PM urmărește dependențele împreună cu TL, QA și DevOps. Echipa a stabilit responsabilitățile, termenele interne și următoarea revizie.

Rezultatul întâlnirii a fost un plan comun de integrare. Prima verificare tehnică propusă a fost funcționarea simultană a paginii locale și a legăturii radio pe ambele plăci. Procesul-verbal nu consemnează măsurători radio.

## Sprint 2 · integrarea mesageriei · 26 octombrie 2026

Am revizuit progresul WEB și EMB. Echipa a prioritizat identificatorii de mesaj, confirmarea ACK, retransmiterea și filtrarea duplicatelor. WEB urmărește sincronizarea istoricului și afișarea stării fiecărui mesaj. TL verifică dacă același ID poate fi urmărit din interfață până la receptor.

Ținta internă pentru MVP este **18 decembrie**. PM și QA au planificat teste în ambele sensuri, întreruperea alimentării și reconectarea. Implementarea poate fi urmărită în [comunicație #4](https://github.com/Stefan-Serafim/Proiect-APD/issues/4) și [interfață #5](https://github.com/Stefan-Serafim/Proiect-APD/issues/5). Validarea integrată rămâne în #6.

## Sprint 3 · prima ieșire în teren · 8 decembrie 2026

La Cetățuia Brașov, pe zăpadă, echipa a testat legătura în exterior. Am recuperat istoricul nodului A și am corelat marcajele operatorului cu captura de pe B. [Fișierul corelat](field/node_a.csv) cuprinde 75 de diagnostice și 7 marcaje. Exportul separat de diagnostic conține aceleași observații și se analizează separat.

| Ce am verificat | Rezultat | Ce putem susține |
|---|---|---|
| Recepții B → A | 75 ID-uri distincte | Eșantion de recepții, fără totalul trimiterilor |
| RSSI | minim −97, medie −75,69, mediană −62, maxim −58 dBm | Semnalul a variat în timpul sesiunii |
| Marcaje găsite pe A | 10, 20, 25, 40, 50 și 75 m | La 75 m există cel puțin o recepție consemnată |
| Marcaj de 100 m | vizibil pe B la 12:51 | Recepție necunoscută. Repetăm cu exporturi pereche |

![Distribuția semnalului și distanțele consemnate în teren](field/field_dashboard.svg)

![Semnalul celor 75 de recepții în funcție de timpul de la pornirea nodului A](field/signal.svg)

Punctele reprezintă recepții individuale. Timpul de la pornire nu măsoară latența. Operatorul a schimbat distanța în timpul sesiunii, iar diagnosticele nu conțin poziția. Nu atribuim automat distanța ultimului mesaj fiecărui punct. [Rezumat calculat](field/receiver.csv).

**Decizie pentru următoarea ieșire** · salvăm exportul emițătorului după fiecare lot, înainte de schimbarea poziției. Verificăm împreună numărul de trimiteri acceptate și ID-urile de la receptor cât timp ambele plăci sunt disponibile.

Sursele întâlnirilor sunt Sprint1.pdf, Sprint2.pdf și Sprint3.pdf ale echipei. Datele de mai sus sunt datele întâlnirilor. Calendarul orientativ al disciplinei rezervă luna ianuarie pentru campania completă. Foile cu semnături rămân în arhiva echipei.

## Analiza pe distanțe · messages.csv

[Raport detaliat](../model/analysis/README.md) · [Date de intrare](../model/messages.csv) · [Indicatori pe scenariu](../model/analysis/by_scenario.csv)

Cele 2.000 de rânduri reproduc modelul de referință. Le analizăm separat de jurnalul radio de la Cetățuie. Din 2.000 de mesaje, 1.580 au primit confirmare din prima, 383 după retransmitere și 37 au rămas fără confirmare. Rata finală de livrare este **98,15%**. Cele 643 de retransmisii includ 111 încercări pentru mesaje care au rămas fără confirmare.

| Mediu | Confirmate / total | RTT median | P95 RTT | Cea mai mare distanță cu cel mult 1% eșecuri |
|---|---:|---:|---:|---:|
| Interior liber | 600 / 600 | 21,48 ms | 30,74 ms | 25 m, ultima poziție din serie |
| Doi pereți | 592 / 600 | 23,59 ms | 423,88 ms | 15 m |
| Exterior | 771 / 800 | 26,56 ms | 429,97 ms | 40 m |

![Latență, livrare și retransmisii pe distanțe](../model/model.svg)

**Ce arată comparația la 25 m.** În interior liber, 92 de mesaje din 100 ajung din prima și toate sunt confirmate în final. Prin doi pereți, 52 ajung din prima, 43 sunt recuperate și 5 rămân fără confirmare. Mediana crește cu numai 5,83 ms, însă P95 urcă de la 217,39 la 624,39 ms. La prezentare arătăm ambele valori pentru a explica întârzierile resimțite la retransmitere.

**Ce verificăm în teren.** În seria de exterior, eșecurile cresc de la 1% la 40 m la 2% la 50 m. Pentru următoarea sesiune propunem o poziție intermediară la 45 m. Marcajul primit la 75 m în jurnalul A rămâne o dovadă punctuală de conectivitate.

## Plan de lucru și criterii de închidere

Termenele de mai jos sunt propuneri interne. Data obligatorie a prezentării se verifică pe e-Learning.

| Prioritate și interval | Responsabili | Rezultat verificabil |
|---|---|---|
| P0 · până la 18 dec. · MVP | TL, EMB, WEB, PROT, QA | C1–C3 filmate sau consemnate pe același build. Ambele telefoane offline, minimum 20 de mesaje în ambele sensuri, ACK, retry, revenire fără resetarea lui A și fără duplicate |
| P0 · înainte de vacanță | DevOps, QA, PM | Probă scurtă de export pe ambele noduri. Verificăm ID, stare, retry, RTT și recuperarea fișierelor |
| P1 · 19 dec.–4 ian. | PM, QA | Revizie de documentație, verificarea scriptului și pregătirea fișelor fără dependență de laborator |
| P0 · 5–12 ian. | PM, QA, TL | Loturi complete în vizibilitate directă, prin pereți și în exterior. Repetăm 75 și 100 m unde condițiile permit |
| P0 · 13–19 ian. | QA, PM, PROT, DevOps | C4 cu grafice din loturi reale, revizie, repetiție cronometrată și versiune identificabilă prin commit |

PM verifică săptămânal #6 cu QA și TL. Pentru fiecare blocaj se notează responsabilul nominal, buildul, pașii de reproducere și dovada necesară pentru închidere. Mutăm o sarcină din lucru în verificare când există artefactul și în finalizat după review. Urmărim [MVP](https://github.com/Stefan-Serafim/Proiect-APD/milestone/2) și [validarea finală](https://github.com/Stefan-Serafim/Proiect-APD/milestone/3). Păstrăm rezultatele nereușite alături de repetări.

### Riscuri urmărite

| Semnal | Impact | Acțiune și responsabil |
|---|---|---|
| Istoricul se suprascrie | Pierdem numitorul pentru rata de eșec | QA exportă după fiecare serie, PM verifică o copie înainte de plecare |
| Placa repornește sau se schimbă firmware-ul | Timpi și ID-uri ambigue | TL separă sesiunile, notează commitul și repetă lotul |
| Zăpadă, alimentare instabilă sau traseu indisponibil | Test exterior incomplet | PM rezervă o zi alternativă și două surse încărcate. Oprim sesiunea dacă echipamentul se umezește |
| ACK lipsește, dar DATA a ajuns | Supraestimăm pierderea radio | PROT compară ID-urile și variația contorului de duplicate |

### Firul prezentării de 12 minute

1. **0–2 min, PM.** Arătăm trecerea de la roluri la integrare și apoi la teren. Explicăm de ce am schimbat procedura de export.
2. **2–4 min, TL și PROT.** Urmărim un ID de la telefon la placa pereche și înapoi prin ACK.
3. **4–9 min, DevOps și TL.** Demonstrăm C1–C3, inclusiv întreruperea lui B și recuperarea.
4. **9–12 min, PM.** Arătăm semnalul din decembrie, apoi graficele C4 după colectare. Precizăm eșantionul, pragul de fiabilitate și ultima distanță verificată. Fiecare membru pregătește răspunsuri despre contribuția proprie.
