AIR MONITOR – FLASK + ESP32

STRUKTURA:
- app.py                 serwer Flask, API, zapis do SQLite
- templates/index.html   struktura strony
- static/style.css       wygląd strony i responsywność
- static/app.js          aktualizacja danych, wykres i tabela
- pomiary.db             baza tworzona automatycznie

URUCHOMIENIE WINDOWS:
1. Otwórz PowerShell w folderze projektu.
2. Wykonaj:
   py -m venv .venv
   .venv\Scripts\activate
   pip install -r requirements.txt
   py app.py
3. Otwórz: http://127.0.0.1:5000

Z INNEGO URZĄDZENIA W TEJ SAMEJ SIECI:
Otwórz http://IP_KOMPUTERA:5000
Adres komputera sprawdzisz poleceniem ipconfig.
Jeśli Windows zapyta o zaporę, zezwól Pythonowi na sieć prywatną.

KONFIGURACJA:
Adres ESP32 ustawiasz w app.py:
ESP32_URL = "http://10.74.71.177"

DANE:
Pomiary są pobierane co 2 sekundy i zapisywane do lokalnej bazy pomiary.db.
Historia działa także po zamknięciu przeglądarki, ale Python musi być uruchomiony,
aby zbierać nowe pomiary.

Strona ma wykres temperatury i wilgotności, zakresy czasu, tabelę ostatnich
odczytów, status połączenia, alarm temperatury oraz eksport CSV.
Wykres korzysta z Chart.js z CDN, więc wymaga dostępu do Internetu w przeglądarce.

Projekt nie mierzy zużycia energii.
