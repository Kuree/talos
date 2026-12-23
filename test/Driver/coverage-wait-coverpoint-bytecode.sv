// RUN: talos --execution-tier=bytecode -O1 %S/coverage-wait-coverpoint.sv -o %t.exe 2>&1 | FileCheck %S/coverage-wait-coverpoint.sv --check-prefix=COMPILE --allow-empty
// RUN: %t.exe | FileCheck %S/coverage-wait-coverpoint.sv
