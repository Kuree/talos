// RUN: talos -O1 --execution-tier=bytecode %S/continuous-delay-packed-member.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/continuous-delay-packed-member.sv --match-full-lines
