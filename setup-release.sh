#!/usr/bin/env bash
# Bir kez çalıştır: imza anahtarı üretir ve GitHub deposunun gizli değerlerine koyar.
set -euo pipefail
cd "$(dirname "$0")"
DIR="${M3_KEY_DIR:-$HOME/m3droid-anahtar}"
KEY="$DIR/m3droid.p12"; PASS="$DIR/parola.txt"
umask 077
mkdir -p "$DIR"
if [[ -f "$KEY" && -f "$PASS" ]]; then
  echo "Var olan anahtar kullanılıyor: $KEY"
else
  T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
  openssl rand -hex 24 > "$PASS"
  openssl req -x509 -newkey rsa:3072 -nodes -sha256 -days 10950 -subj "/CN=TechGuru4Lyfe" -keyout "$T/k.pem" -out "$T/c.pem" 2>/dev/null
  openssl pkcs12 -export -name m3droid -inkey "$T/k.pem" -in "$T/c.pem" -out "$KEY" -passout "file:$PASS"
  echo "Anahtar oluşturuldu: $KEY"
fi
base64 "$KEY" | tr -d '\n' | gh secret set M3_KEYSTORE_B64
tr -d '\n' < "$PASS" | gh secret set M3_KEY_PASSWORD
echo "Tamam. ÖNEMLİ: $DIR klasörünü yedekle, kimseyle paylaşma. Kaybolursa uygulamaya güncelleme çıkaramazsın."
