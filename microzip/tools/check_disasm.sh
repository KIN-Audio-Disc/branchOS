#!/usr/bin/env bash
# §10: fill in the `backend` column of operator_report.json from a target build.
#
#   tools/check_disasm.sh <elf> [objdump]
#
# Any kernel that should be MVE but shows no Helium instructions is a build
# defect (§11), not a performance note.
set -euo pipefail
ELF="${1:?usage: check_disasm.sh <elf> [objdump]}"
OBJDUMP="${2:-arm-none-eabi-objdump}"

KERNELS=(arm_svdf_s8 arm_svdf_state_s16_s8 arm_fully_connected_s4 arm_convolve_wrapper_s8
         arm_depthwise_conv_wrapper_s8 arm_elementwise_mul_s8 arm_elementwise_add_s8
         arm_hard_swish_precise_s8)
MVE_RE='vldrb|vldrh|vmladav|vmlas|vpst|vpsel|vdup\.|vstrb'

printf '%-34s %s\n' KERNEL BACKEND
for k in "${KERNELS[@]}"; do
  body=$("$OBJDUMP" -d "$ELF" | awk -v f="<$k>:" '$0 ~ f {p=1; next} p && /^$/ {exit} p')
  if [ -z "$body" ]; then
    printf '%-34s %s\n' "$k" "absent (gc-sections?)"
  elif echo "$body" | grep -qE "$MVE_RE"; then
    printf '%-34s %s\n' "$k" "MVE"
  else
    printf '%-34s %s\n' "$k" "C/DSP  <-- BUILD DEFECT if MVE expected"
  fi
done
