# Latență, livrare și retransmisii

Rulați `python scripts/plot_metrics.py --model` din rădăcina proiectului. Graficele din teren rămân în `build/metrics`. Exemplul apare separat în `build/metrics/model`.

![Șase grafice pentru trei scenarii ipotetice](model.svg)

Modelul generează 100 de mesaje pentru fiecare dintre 20 de combinații de distanță și mediu. Folosește valoarea inițială 20261208 și cel mult patru încercări independente per mesaj. Probabilitatea de a nu primi confirmarea la o încercare este min(0,92, 0,025 + k × distanța în metri / 20). Coeficientul k este 0,06 în interior liber, 0,34 pentru doi pereți și 0,13 în exterior.

Pentru o confirmare, RTT în milisecunde este 12 + 0,15 × distanța + 200 × numărul de retransmisii + o variație uniformă între 0 și 15. Parametrii sunt ilustrativi. Folosiți exemplul pentru verificarea scriptului și păstrați-l separat de evaluarea echipamentului.

[Cele 2.000 de mesaje generate](model_messages.csv) · [Statistici pe distanțe](model_summary.csv)
