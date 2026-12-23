// RUN: talos -O1 --execution-tier=bytecode %S/always-star-selected-missing.sv -o %t.exe
// RUN: %t.exe 2>&1 | FileCheck %S/always-star-selected-missing.sv --implicit-check-not=null --implicit-check-not=arning --implicit-check-not=rror
