#!/usr/bin/env bash
# =============================================================================
# Ruleaza clang-tidy pe sursele proiectului.
#
# Utilizare:
#   ./scripts/run-clang-tidy.sh              # surse proprii (recomandat)
#   ./scripts/run-clang-tidy.sh --all        # + fisiere gSOAP generate
#
# Rezultatul se salveaza in:
#   reports/clang-tidy-latest.log   (ultimul raport complet)
#   reports/clang-tidy-summary.txt  (rezumat: erori per fisier)
# =============================================================================
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

INCLUDE_ALL=0
for arg in "$@"; do
    [[ "${arg}" == "--all" ]] && INCLUDE_ALL=1
done

REPORT_DIR="${ROOT}/reports"
LOG_FILE="${REPORT_DIR}/clang-tidy-latest.log"
SUMMARY_FILE="${REPORT_DIR}/clang-tidy-summary.txt"

if ! command -v clang-tidy >/dev/null 2>&1; then
    echo "clang-tidy lipseste. Instaleaza: sudo apt install clang-tidy"
    exit 1
fi

mkdir -p "${REPORT_DIR}"

if [[ ! -f compile_commands.json ]]; then
    echo "[tidy] Generez compile_commands.json ..."
    if command -v bear >/dev/null 2>&1; then
        bear -- make -j1 all
    elif command -v compiledb >/dev/null 2>&1; then
        compiledb -n make all
    else
        echo "Lipseste bear sau compiledb."
        echo "  sudo apt install bear"
        exit 1
    fi
fi

PROJECT_SRCS=(
    src/server.c
    src/soapds.c
    src/admin_client.c
    src/remote_client.c
    src/config_loader.c
    src/jobqueue.c
    src/processing.cpp
    src/demo_milestone1.cpp
    src/unixds.c
    src/inetds2.c
    src/threeds.c
    src/inetsample2.c
    src/client.c
)

GENERATED_SRCS=(
    src/soapC.c
    src/soapServer.c
    src/soapClient.c
    src/soapServerLib.c
    src/soapClientLib.c
)

if [[ "${INCLUDE_ALL}" -eq 1 ]]; then
    SOURCES=("${PROJECT_SRCS[@]}" "${GENERATED_SRCS[@]}")
    echo "[tidy] Mod --all: inclusiv gSOAP generat (poate dura 10-30+ min)"
else
    SOURCES=("${PROJECT_SRCS[@]}")
    echo "[tidy] Surse proprii (fara soapC.c / soapClient.c / soapServer.c)"
fi

TOTAL="${#SOURCES[@]}"
echo "[tidy] Fisiere: ${TOTAL}"
echo "[tidy] Raport complet: ${LOG_FILE}"
echo "[tidy] Rezumat:         ${SUMMARY_FILE}"
echo ""

: > "${LOG_FILE}"
: > "${SUMMARY_FILE}"
echo "Clang-Tidy raport - $(date -Iseconds)" >> "${LOG_FILE}"
echo "Mod: $([[ ${INCLUDE_ALL} -eq 1 ]] && echo --all || echo project-only)" >> "${LOG_FILE}"
echo "" >> "${LOG_FILE}"

FAIL_FILES=0
TOTAL_ERRORS=0
IDX=0

for src in "${SOURCES[@]}"; do
    IDX=$((IDX + 1))
    echo "[${IDX}/${TOTAL}] ${src} ..."

    OUT="$(mktemp)"
    set +e
    clang-tidy -p "${ROOT}" "${src}" >"${OUT}" 2>&1
    RC=$?
    set -e

    {
        echo "======================================================================"
        echo "[${IDX}/${TOTAL}] ${src}  (exit=${RC})"
        echo "======================================================================"
        cat "${OUT}"
        echo ""
    } >> "${LOG_FILE}"

    # Numara liniile marcate ca error de clang-tidy (WarningsAsErrors)
    ERR_COUNT="$(grep -cE ': error:|error: ' "${OUT}" 2>/dev/null || true)"
  ERR_COUNT="${ERR_COUNT:-0}"
    TOTAL_ERRORS=$((TOTAL_ERRORS + ERR_COUNT))

    if [[ ${RC} -ne 0 || ${ERR_COUNT} -gt 0 ]]; then
        FAIL_FILES=$((FAIL_FILES + 1))
        STATUS="FAIL (${ERR_COUNT} erori)"
    else
        STATUS="OK"
    fi

    printf '%-40s %s\n' "${src}" "${STATUS}" >> "${SUMMARY_FILE}"
    echo "  -> ${STATUS}"

    rm -f "${OUT}"
done

echo "" >> "${SUMMARY_FILE}"
echo "Total fisiere: ${TOTAL}" >> "${SUMMARY_FILE}"
echo "Fisiere cu probleme: ${FAIL_FILES}" >> "${SUMMARY_FILE}"
echo "Total erori (aprox.): ${TOTAL_ERRORS}" >> "${SUMMARY_FILE}"

echo ""
echo "=============================================="
echo "  GATA. Rezultatul este in:"
echo "    ${LOG_FILE}"
echo "    ${SUMMARY_FILE}"
echo "----------------------------------------------"
echo "  Fisiere cu probleme: ${FAIL_FILES}/${TOTAL}"
echo "  Total erori (aprox.): ${TOTAL_ERRORS}"
echo "=============================================="
echo ""
echo "Vezi doar erorile:"
echo "  grep ': error:' reports/clang-tidy-latest.log | less"
echo "Vezi rezumatul:"
echo "  cat reports/clang-tidy-summary.txt"

[[ ${FAIL_FILES} -eq 0 ]]
