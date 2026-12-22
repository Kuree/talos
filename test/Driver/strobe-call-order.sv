// RUN: talos -O3 %s -o %t
// RUN: %t > %t.out
// RUN: FileCheck %s < %t.out

// $strobe calls of one time step display in the order they were executed (IEEE
// 1800-2023 4.4.2.9, 21.2.2). The order followed the names of the generated
// functions, where 100 comes before 99, so this needs enough calls to reach a
// number with one more digit.
module top;
  bit m;
  initial begin
    #1 m = 1;
    $strobe("01 %b", m); $strobe("02 %b", m); $strobe("03 %b", m);
    $strobe("04 %b", m); $strobe("05 %b", m); $strobe("06 %b", m);
    $strobe("07 %b", m); $strobe("08 %b", m); $strobe("09 %b", m);
    $strobe("10 %b", m); $strobe("11 %b", m); $strobe("12 %b", m);
    $strobe("13 %b", m); $strobe("14 %b", m); $strobe("15 %b", m);
    $strobe("16 %b", m); $strobe("17 %b", m); $strobe("18 %b", m);
    $strobe("19 %b", m); $strobe("20 %b", m); $strobe("21 %b", m);
    $strobe("22 %b", m); $strobe("23 %b", m); $strobe("24 %b", m);
    $strobe("25 %b", m); $strobe("26 %b", m); $strobe("27 %b", m);
    $strobe("28 %b", m); $strobe("29 %b", m); $strobe("30 %b", m);
    $strobe("31 %b", m); $strobe("32 %b", m); $strobe("33 %b", m);
    $strobe("34 %b", m); $strobe("35 %b", m); $strobe("36 %b", m);
    $strobe("37 %b", m); $strobe("38 %b", m); $strobe("39 %b", m);
    $strobe("40 %b", m); $strobe("41 %b", m); $strobe("42 %b", m);
    #1 $finish;
  end
endmodule

// CHECK: 01 1
// CHECK-NEXT: 02 1
// CHECK-NEXT: 03 1
// CHECK-NEXT: 04 1
// CHECK-NEXT: 05 1
// CHECK-NEXT: 06 1
// CHECK-NEXT: 07 1
// CHECK-NEXT: 08 1
// CHECK-NEXT: 09 1
// CHECK-NEXT: 10 1
// CHECK-NEXT: 11 1
// CHECK-NEXT: 12 1
// CHECK-NEXT: 13 1
// CHECK-NEXT: 14 1
// CHECK-NEXT: 15 1
// CHECK-NEXT: 16 1
// CHECK-NEXT: 17 1
// CHECK-NEXT: 18 1
// CHECK-NEXT: 19 1
// CHECK-NEXT: 20 1
// CHECK-NEXT: 21 1
// CHECK-NEXT: 22 1
// CHECK-NEXT: 23 1
// CHECK-NEXT: 24 1
// CHECK-NEXT: 25 1
// CHECK-NEXT: 26 1
// CHECK-NEXT: 27 1
// CHECK-NEXT: 28 1
// CHECK-NEXT: 29 1
// CHECK-NEXT: 30 1
// CHECK-NEXT: 31 1
// CHECK-NEXT: 32 1
// CHECK-NEXT: 33 1
// CHECK-NEXT: 34 1
// CHECK-NEXT: 35 1
// CHECK-NEXT: 36 1
// CHECK-NEXT: 37 1
// CHECK-NEXT: 38 1
// CHECK-NEXT: 39 1
// CHECK-NEXT: 40 1
// CHECK-NEXT: 41 1
// CHECK-NEXT: 42 1
