#!/usr/bin/env bash
set -euo pipefail

# Генерирует самоподписанный сертификат для локальной разработки.
# Для демо на другой машине замените SAN на реальный hostname/IP.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CERT_DIR="${ROOT_DIR}/certs"

mkdir -p "${CERT_DIR}"

openssl req -x509 -newkey rsa:2048 -nodes \
  -keyout "${CERT_DIR}/server.key" \
  -out "${CERT_DIR}/server.crt" \
  -days 365 \
  -subj "/CN=localhost" \
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"

chmod 600 "${CERT_DIR}/server.key"

echo "certificate: ${CERT_DIR}/server.crt"
echo "private key: ${CERT_DIR}/server.key"
