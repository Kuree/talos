// RUN: %talos --std=1800-2023 -O1 --execution-tier=bytecode -o %t %S/functional-bin-tolerance-range.sv
// RUN: %t 2>&1 | FileCheck %S/functional-bin-tolerance-range.sv
