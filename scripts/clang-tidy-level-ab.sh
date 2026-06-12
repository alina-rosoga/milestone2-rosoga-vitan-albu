#!/usr/bin/env bash
# Ruleaza clang-tidy nivel A+B folosind .clang-tidy (fara --checks manual).
# Utilizare: ./scripts/clang-tidy-level-ab.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"
exec ./scripts/run-clang-tidy.sh "$@"
