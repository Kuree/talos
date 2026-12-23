// RUN: talos -O1 --execution-tier=bytecode %S/continuous-delay-containers.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/continuous-delay-containers.sv --match-full-lines
