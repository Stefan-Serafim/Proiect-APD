# Validarea pe hardware

Acest protocol verifică sistemul complet, cu două plăci ESP32 și două telefoane, fără acces la internet. Nu înlocuiește rezultatele măsurate: completați `tests/results/hardware-validation.csv` după rularea efectivă.

## Pregătire

1. Construiți și flash-uiți Node A și Node B conform instrucțiunilor din README.
2. Deschideți câte un monitor serial la 115200 baud pentru fiecare placă.
3. Verificați în ambele monitoare că apare `ESP-NOW CCMP encryption enabled for unicast peers`.
4. Așteptați descoperirea reciprocă și rulați `/info` pe fiecare placă. Notați `espnow_peers` și `encrypted`; pentru configurația cu două noduri trebuie să existe un peer ESP-NOW criptat pe fiecare placă.
5. Conectați fiecare telefon la SoftAP-ul plăcii sale și deschideți adresa afișată în monitor (`192.168.4.1` pentru Node A și `192.168.5.1` pentru Node B).

Cheia implicită din surse este publică și este destinată doar demonstrației de laborator. Înlocuiți `CONFIG_APP_ESPNOW_KEY_HEX` cu aceeași cheie privată pe ambele noduri înaintea unei utilizări reale. HELLO-ul de descoperire este broadcast și rămâne necriptat; cadrele unicast de mesagerie, ACK și test folosesc CCMP.

## Cazuri de test

Pentru fiecare caz notați versiunea commitului, plăcile, telefoanele, canalul, distanța și ora. Repetați fiecare caz de trei ori.

| ID | Pași | Rezultat așteptat |
| --- | --- | --- |
| HW-01 Conectare | Conectați fiecare telefon la SoftAP-ul lui; încărcați chatul. | Pagina se încarcă pe ambele telefoane, iar peer-ul apare online. |
| HW-02 Node A → B | Trimiteți un mesaj unic de la telefonul A către B. | Mesajul apare pe B; A afișează livrarea după ACK. |
| HW-03 Node B → A | Repetați în direcția opusă. | Mesajul apare pe A; B afișează livrarea după ACK. |
| HW-04 Retransmisie | Pe B rulați `/dropnextack`, apoi trimiteți un mesaj A → B. | B afișează mesajul o singură dată; A primește ACK după retransmisie și indică cel puțin o reîncercare. |
| HW-05 Reconectare | Opriți și reporniți B; așteptați peer online, apoi trimiteți un mesaj în ambele sensuri. | Peer-ul revine online, iar schimbul de mesaje funcționează din nou. |
| HW-06 Măsurători | La fiecare distanță, rulați testul burst din interfața web și exportați CSV-ul. Rulați separat `/test 100` din consola serială pentru măsurarea PING/PONG a firmware-ului. | Înregistrați RTT, pierderi, RSSI și retransmisii; cele două teste măsoară fluxuri diferite. |

Pentru HW-06 păstrați aceeași orientare a plăcilor și aceeași poziție a antenelor. Notați obstacolele și interferențele Wi-Fi vizibile. Faceți măsurători la 1 m, 5 m, 10 m și apoi la fiecare 5 m până când comunicarea nu mai este fiabilă. Nu transformați testele cu `/loss` sau `/dropnextack` în rezultate de rază; acestea sunt doar teste controlate ale mecanismelor de recuperare.

## Situația măsurătorilor

Nu există rezultate hardware în repository la momentul adăugării protocolului. Nu completați cu valori estimate; păstrați rândurile ca `NOT_RUN` până când testele au fost executate pe plăci.
