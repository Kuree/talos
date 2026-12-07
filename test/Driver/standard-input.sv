// RUN: talos -O1 -fno-lto %s -o %t
// RUN: cat %S/Inputs/standard-input.txt | %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 21.3.1 (lrm-2023.txt:43880-43883) opens STDIN for
// reading and STDOUT and STDERR for append.
module top;
  localparam int STDIN = 32'h8000_0000;
  localparam int STDOUT = 32'h8000_0001;
  localparam int STDERR = 32'h8000_0002;
  int character, status, count, number, code;
  byte raw;
  string line, word, message;

  initial begin
    character = $fgetc(STDIN);
    $display("first=%0d", character);
    status = $ungetc("Q", STDIN);
    character = $fgetc(STDIN);
    $display("pushback=%0d:%0d", status, character);
    count = $fgets(line, STDIN);
    $write("line=%0d:%s", count, line);
    count = $fscanf(STDIN, "%d %s", number, word);
    $display("scan=%0d:%0d:%s", count, number, word);
    count = $fread(raw, STDIN);
    $display("binary=%0d:%0d", count, raw);
    $display("before-eof=%0d", $feof(STDIN));
    character = $fgetc(STDIN);
    code = $ferror(STDIN, message);
    $display("eof=%0d:%0d:%0d", character, $feof(STDIN), code);

    character = $fgetc(STDOUT);
    code = $ferror(STDOUT, message);
    $display("stdout-read=%0d:%0d", character, code != 0);
    character = $fgetc(STDERR);
    code = $ferror(STDERR, message);
    $display("stderr-read=%0d:%0d", character, code != 0);
  end
endmodule

// CHECK: first=65
// CHECK-NEXT: pushback=0:81
// CHECK-NEXT: line=6:hello
// CHECK-NEXT: scan=2:42:talos
// CHECK-NEXT: binary=1:10
// CHECK-NEXT: before-eof=0
// CHECK-NEXT: eof=-1:1:0
// CHECK-NEXT: stdout-read=-1:1
// CHECK-NEXT: stderr-read=-1:1
