// RUN: %split-file %s %t
// RUN: not talos %t/number.sv -o %t.x 2>&1 | FileCheck %s --check-prefix=NUMBER
// RUN: not talos %t/bytes.sv -o %t.x 2>&1 | FileCheck %s --check-prefix=BYTES
// RUN: talos %t/valid.sv -o %t.x
// RUN: %t.x | FileCheck %s --check-prefix=VALID --match-full-lines

// IEEE 1800-2023 21.2.1.1, 21.3.3: a parameter can be the format. Its
// conversions are known, so that one that cannot print the type of its argument
// is refused, as in a literal format; before, it printed the text of the
// assignment pattern as a number.

//--- number.sv
module top;
  typedef struct {int n;} packet;
  packet p;
  localparam string format = "%0d";
  initial $display("%s", $sformatf(format, p));
endmodule
// NUMBER: number.sv":5:{{[0-9]+}}): error: argument type does not match format specifier '%d'

//--- bytes.sv
module top;
  byte b[2];
  localparam string format = "%0d";
  initial $display("%s", $sformatf(format, b));
endmodule
// BYTES: bytes.sv":4:{{[0-9]+}}): error: argument type does not match format specifier '%d'

//--- valid.sv
module top;
  typedef struct packed {logic valid;} flag;
  wire flag net;
  assign net = 1'b1;
  byte b[2] = '{65, 66};
  localparam string both = "%p %s";
  string pattern = "%p", strength = "%v", text = "%s";
  typedef enum byte {CYAN = 67, DUN = 68} letter;
  letter letters[2] = '{CYAN, DUN}, queue[$] = '{DUN};
  initial #1 begin
    $display("%s", $sformatf(both, b, b));
    $display("%s %s", $sformatf(pattern, net), $sformatf(strength, net));
    $display("%s %s", $sformatf(text, letters), $sformatf(pattern, letters));
    $display("%s %s", $sformatf(text, queue), $sformatf(pattern, queue));
  end
endmodule
// VALID: '{65, 66} AB
// VALID-NEXT: '{valid:1} St1
// VALID-NEXT: CD '{CYAN, DUN}
// VALID-NEXT: D '{DUN}
