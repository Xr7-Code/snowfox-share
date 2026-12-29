# snowfox-share

Datei im lokalen Netzwerk freigeben: QR-Code scannen oder Link eintippen, fertig.
Plugin für das SnowFoxOS-CLI, geschrieben in C.

## Installation

    sudo snowfox stash install snowfox-share
    # oder: sudo snowfox stash install <git-url>
    # oder lokal: sudo ./install.sh

## Benutzung

    snowfox share film.mkv
    snowfox share -p 9000 backup.tar.gz
    snowfox share -i wlan0 foto.jpg

Beenden mit **Strg+C**. Der Server stoppt und der Firewall-Port wird geschlossen.

Am Terminal-Empfänger: `wget --content-disposition <link>` oder `curl -LOJ <link>`.
Abgebrochen? Fortsetzen mit `wget -c -O <dateiname> <link>`.

## Eigenschaften

- Keine Größenbegrenzung (`sendfile`, 64-Bit-Offsets, kaum RAM-Verbrauch)
- Abgebrochene Downloads lassen sich fortsetzen (HTTP Range)
- Mehrere Empfänger gleichzeitig
- Zufälliger Link pro Freigabe, es ist nur diese eine Datei erreichbar
- Ist ufw aktiv, wird der Port nur für das eigene Subnetz und nur
  während der Freigabe geöffnet (sudo-Passwort nötig)

## Grenzen

- Nur im selben Netzwerk (WLAN/LAN), nicht über das Internet
- HTTP ist unverschlüsselt: nicht in fremden oder öffentlichen Netzen verwenden
- Gast-WLANs mit Client-Isolation blockieren die Verbindung
- Nur einzelne Dateien; Ordner vorher mit `tar` packen
- Wird der Prozess hart beendet (`kill -9`) oder das Terminal geschlossen,
  kann die ufw-Regel stehen bleiben: `sudo ufw status numbered`
