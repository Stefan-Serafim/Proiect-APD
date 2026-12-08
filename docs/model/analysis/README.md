# Analiza mesajelor

[Doi pereți](scenario_1.svg) · [Exterior](scenario_2.svg) · [Interior liber](scenario_3.svg)

Mesaje analizate — 2.000. Combinații de mediu și distanță — 20.

Toate înregistrările coincid cu modelul de referință din `docs/model/model_messages.csv` după uniformizarea diacriticelor și a numerelor. Le numărăm o singură dată. Captura RSSI de pe nodul A este o sursă separată.

Valori ignorate în coloane fără antet — 1. Toate cele șase câmpuri de analiză au fost păstrate.

## Rezultate pe scenariu

Ultima distanță este cea mai mare poziție din tabel cu cel mult 1% eșecuri. Pragul se aplică separat fiecărei poziții. Totalul combină mesajele individuale, cu ponderi date de numărul de rânduri.

| Mediu | Mesaje | Din prima | Recuperate | Eșecuri | Eșec (%) | Retry total | Ultima distanță (m) |
|---|---:|---:|---:|---:|---:|---:|---:|
| Doi pereți | 600 | 451 | 141 | 8 | 1,33 | 224 | 15 |
| Exterior | 800 | 559 | 212 | 29 | 3,62 | 388 | 40 |
| Interior liber | 600 | 570 | 30 | 0 | 0 | 31 | 25 |
| Total | 2000 | 1580 | 383 | 37 | 1,85 | 643 | — |

## Latență și livrare pe distanțe

RTT este în milisecunde. Media, deviația standard de populație (σ), mediana și percentila 95 folosesc doar confirmările. P95 este observația de rang ⌈0,95 × n⌉. Procentele folosesc toate mesajele din rând. Retransmisiile includ și încercările mesajelor fără confirmare.

| Mediu | m | N | Prima (%) | Retry reușit (%) | Eșec (%) | Media | σ | Mediana | P95 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Doi pereți | 1 | 100 | 96 | 4 | 0 | 28,04 | 39,05 | 21 | 26,87 |
| Doi pereți | 5 | 100 | 89 | 11 | 0 | 45,93 | 78,86 | 20,37 | 221,22 |
| Doi pereți | 10 | 100 | 75 | 25 | 0 | 85,42 | 123,21 | 23,94 | 415,71 |
| Doi pereți | 15 | 100 | 72 | 27 | 1 | 100,45 | 147,2 | 25,22 | 426,42 |
| Doi pereți | 20 | 100 | 67 | 31 | 2 | 111,92 | 149,26 | 24,96 | 426,36 |
| Doi pereți | 25 | 100 | 52 | 43 | 5 | 166,77 | 189,42 | 29,41 | 624,39 |
| Exterior | 1 | 100 | 94 | 6 | 0 | 31,51 | 48,13 | 20,24 | 214,02 |
| Exterior | 10 | 100 | 94 | 6 | 0 | 34,78 | 59,07 | 21,37 | 215,12 |
| Exterior | 20 | 100 | 86 | 14 | 0 | 54,34 | 83,05 | 23,71 | 223,4 |
| Exterior | 25 | 100 | 76 | 24 | 0 | 80,72 | 111,72 | 24,97 | 230,19 |
| Exterior | 40 | 100 | 71 | 28 | 1 | 107,29 | 152,82 | 27,15 | 429,07 |
| Exterior | 50 | 100 | 63 | 35 | 2 | 133,22 | 163,03 | 30,55 | 433,92 |
| Exterior | 75 | 100 | 48 | 44 | 8 | 158,57 | 148,8 | 37,9 | 431,16 |
| Exterior | 100 | 100 | 27 | 55 | 18 | 257 | 203,86 | 236 | 635,13 |
| Interior liber | 1 | 100 | 98 | 2 | 0 | 22,84 | 28,73 | 18,12 | 26,13 |
| Interior liber | 5 | 100 | 97 | 3 | 0 | 26,56 | 34,81 | 20,88 | 27,55 |
| Interior liber | 10 | 100 | 96 | 4 | 0 | 29,79 | 39,19 | 22,42 | 28,13 |
| Interior liber | 15 | 100 | 94 | 6 | 0 | 35,59 | 58,58 | 22,19 | 222,39 |
| Interior liber | 20 | 100 | 93 | 7 | 0 | 36,16 | 51,26 | 22,66 | 216,18 |
| Interior liber | 25 | 100 | 92 | 8 | 0 | 39,26 | 54,36 | 23,58 | 217,39 |

[CSV pe distanțe](by_distance.csv) · [CSV pe scenarii](by_scenario.csv)

Fiecare rând de intrare reprezintă o trimitere acceptată. Fără jurnale pereche, lipsa confirmării poate însemna pierderea mesajului sau a răspunsului. Fișierul nu separă sensurile și nu identifică sesiuni independente. Pragul de 500 ms din CSV se referă la RTT, fără măsurarea duratei în browser.
