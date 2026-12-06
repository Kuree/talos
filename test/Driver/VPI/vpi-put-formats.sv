// RUN: %target_clang %target_pic -c %S/Inputs/vpi-put-formats.c -I%resource_dir/include -o %t.o
// RUN: talos --execution-tier=native --vpi=full -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  logic [11:0] four = 0;
  bit [11:0] two = 0;
  logic [67:0] wide_four = 0;
  bit [67:0] wide_two = 0;
  time stamp = 0;
  string message;
  real number = 0.0;
  logic [11:0] driver = 12'h123;
  wire [11:0] driven = driver;
  import "DPI-C" context function void exercise_formats();
  import "DPI-C" context function void check_delayed_put();
  initial begin
    #1 exercise_formats();
    #3 check_delayed_put();
    #2 $finish;
  end
endmodule

// CHECK: octal top.four: 000xxxzzz111 (ok)
// CHECK-NEXT: octal top.two: 000000000111 (ok)
// CHECK-NEXT: hex top.four: 1111zzzzxxxx (ok)
// CHECK-NEXT: hex top.two: 111100000000 (ok)
// CHECK-NEXT: decimal top.four: 000000000001 (ok)
// CHECK-NEXT: decimal top.two: 000000000001 (ok)
// CHECK-NEXT: short string top.four: 000001000001 (ok)
// CHECK-NEXT: short string top.two: 000001000001 (ok)
// CHECK-NEXT: long string top.four: 111101000010 (ok)
// CHECK-NEXT: long string top.two: 111101000010 (ok)
// CHECK-NEXT: time top.four: 101001010111 (ok)
// CHECK-NEXT: time top.two: 101001010111 (ok)
// CHECK-NEXT: time top.stamp: 1000000000000000000000000000000100000000000000000000101001010111 (ok)
// CHECK-NEXT: wide time top.wide_four: 00001000000000000000000000000000000100000000000000000000101001010111 (ok)
// CHECK-NEXT: wide octal top.wide_four: 11zzz000000000000000000000000000000000000000000000000000000000001xxx (ok)
// CHECK-NEXT: wide octal top.wide_two: 11000000000000000000000000000000000000000000000000000000000000001000 (ok)
// CHECK-NEXT: wide decimal top.wide_four: 10010000000000000000000000000000000000000000000000000000000000010001 (ok)
// CHECK-NEXT: wide decimal top.wide_two: 10010000000000000000000000000000000000000000000000000000000000010001 (ok)
// CHECK-NEXT: invalid octal top.four: 101001010111 (invalid octal digit in VPI write)
// CHECK-NEXT: invalid hex top.four: 101001010111 (invalid hexadecimal digit in VPI write)
// CHECK-NEXT: invalid decimal top.four: 101001010111 (invalid decimal digit in VPI write)
// CHECK-NEXT: managed string top.message: 0111000001100001011000110110101101100101011001000010000001110100011001010111100001110100 (ok)
// CHECK-NEXT: hex to real top.number: 42 (ok)
// CHECK-NEXT: string to real top.number: 42 (vpiStringVal is not valid for a real VPI write)
// CHECK-NEXT: force top.driven: 0001xxxxzzzz (ok)
// CHECK-NEXT: release as hex: 123
// CHECK-NEXT: release top.driven: 000100100011 (ok)
// CHECK-NEXT: delayed put pending: 1 (ok)
// CHECK-NEXT: before delay top.four: 101001010111 (ok)
// CHECK-NEXT: after delay top.four: 000zzzxxx101 (ok)
