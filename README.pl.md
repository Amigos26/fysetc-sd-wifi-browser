# Serwer plików FYSETC SD-WiFi

[English](README.md)

Firmware dla **FYSETC SD-WiFi v2.1 (ESP8285H16, 2 MB flash)**. Pozwala przeglądać i pobierać pliki z karty microSD przez lokalną sieć Wi-Fi. Panel, przeglądarka plików oraz komunikaty aktualizacji korzystają z preferowanego języka przeglądarki. Dla polskich ustawień wyświetla się polski. Domyślny język to angielski.

## Jak działa

| Adres | Funkcja |
| --- | --- |
| `/` i `/status` | Pokazują stan adaptera i nazwę połączonej sieci Wi-Fi. Automatycznie otwierają katalog główny karty i pokazują pojemność oraz format woluminu. Na tej samej stronie jest podpisane OTA i Restart. |
| `/files` | Umożliwia przechodzenie między folderami i pobieranie plików. Błędy karty pojawiają się w panelu plików. |
| `/api/status` | Zwraca JSON z czasem pracy, stanem Wi-Fi, wersją firmware’u, wolną pamięcią i powodem ostatniego resetu. |
| `/dir` i `/download` | Udostępniają pliki przez HTTP zgodnie z konwencją ezShare. |

Korzystaj z adaptera w zaufanej sieci lokalnej. Dostęp do karty jest tylko do odczytu. Płytka v2.1 współdzieli magistralę SPI z urządzeniem nadrzędnym, bez sprzętowego multipleksera. Firmware przed montowaniem sprawdza zajętość magistrali, a po odczycie ją zwalnia. Przetestuj adapter przy bezczynnym urządzeniu nadrzędnym, zanim użyjesz go ze sprzętem, który stale zapisuje na kartę.

Po utracie Wi-Fi w trakcie pracy adapter przez 60 sekund próbuje odzyskać połączenie. Jeśli nadal jest offline, uruchamia punkt dostępowy `CpapDash-XXXX` z konfiguracją Wi-Fi pod adresem `http://192.168.4.1`. Dotychczasowa sieć pozostaje zapisana. Po wygaśnięciu portalu adapter ponownie próbuje się z nią połączyć.

## Kompilacja i instalacja

Zainstaluj [PlatformIO](https://platformio.org/install/cli) i w katalogu projektu uruchom:

```sh
pio run -e cpapdash
```

PlatformIO zapisze obraz jako `.pio/build/cpapdash/firmware.bin`. Domyślna kompilacja pozwala przeglądać pliki i restartować adapter. Aby włączyć podpisane OTA, dodaj klucz publiczny przed kompilacją. Pierwszą instalację przez USB2UART wykonaj zgodnie z [instrukcją dla płytki](docs/HARDWARE.md). Po podłączeniu adaptera do Wi-Fi otwórz jego adres IP w przeglądarce.

## Podpisane aktualizacje OTA

Wygeneruj lokalny klucz za pomocą OpenSSL i Pythona 3. Narzędzie zapisze w źródłach wyłącznie część publiczną:

```sh
umask 077
mkdir -p .ota
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out .ota/signing-key.pem
python3 tools/provision_ota_key.py .ota/signing-key.pem
pio run -e cpapdash
```

Wgraj tak zbudowany surowy obraz raz przez USB2UART albo istniejący zgodny mechanizm aktualizacji. Klucz prywatny zostaw lokalnie. Przy kolejnych aktualizacjach zwiększ `OTA_RELEASE` w `src/config.h` i ustaw nową wersję wyświetlaną w `src/config.h` i `platformio.ini`. Następnie skompiluj i podpisz obraz:

```sh
pio run -e cpapdash
python3 tools/sign_ota.py .pio/build/cpapdash/firmware.bin \
  --key .ota/signing-key.pem --output firmware-podpisany.bin
```

W panelu **Aktualizacja OTA** wybierz `firmware-podpisany.bin`. Adapter sprawdza podpis przed zapisem obrazu w obszarze aktualizacji, a przed restartem sprawdza jego sumę kontrolną. Odrzuca starsze lub równe numery wydania. Aktualizacja zapisuje dane do pamięci flash ESP8285. Karta microSD nie jest potrzebna do instalacji firmware’u.

## Pochodzenie i licencja

Projekt bazuje na [hms-cpap-arduino](https://github.com/hms-homelab/hms-cpap-arduino) od commitu `5df7c04`. Kod jest dostępny na [licencji MIT](LICENSE).
