// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s
// RUN: %t.2s | FileCheck %s --check-prefix=TWOSTATE
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Replicated assignment patterns stored to dynamic indices and part-selects
// across packed/unpacked arrays, structs, unions, unaligned packed fields,
// overhanging slices, large (>512-byte) rows, and watched destinations
// (IEEE 1800-2023 7.4.5, 10.9.1, 11.5.1).

module tb;
  typedef struct packed {
    logic [15:0] a;
    bit [15:0] b;
  } ps_t;
  typedef struct {
    int a;
    int b;
  } us_t;
  typedef union packed {
    logic [31:0] w;
    logic [1:0][15:0] h;
  } pu_t;
  typedef union {
    longint q;
    int d;
  } uu_t;
  typedef struct packed {
    logic [3:0][7:0][31:0] rows;
    logic flag;
  } unaligned_t;
  typedef logic [7:0][31:0] row8_t;

  logic clk = 0;
  always #5 clk = ~clk;

  logic [7:0][31:0] p4 [4] = '{default: '0};
  bit [3:0][7:0][31:0] p2 = '0;
  logic [31:0] u4 [4][8] = '{default: '0};
  int u2 [4][8] = '{default: 0};
  ps_t ps [4][8];
  us_t us [4][4];
  pu_t pu [4][8];
  uu_t uu [4][4];
  logic [16:0][7:0] odd17 [4] = '{default: '0};
  bit [255:0][31:0] big [2] = '{default: '0};
  unaligned_t unaligned = '{rows: '0, flag: 1'b1};
  logic [511:0] dynvec = '0;
  logic [7:0][31:0] comb_arr [4] = '{default: '0};
  logic [31:0] watched_sum;
  logic [31:0] comb_sum;

  logic [2:0] idx = 0;
  logic [31:0] val = 32'h12345678;
  int slice_off = 0;
  int step = 0;

  always_comb begin
    comb_arr[idx[1:0]] = '{default: val};
    watched_sum = p4[0][0] ^ p4[1][7] ^ p4[2][3] ^ p4[3][5];
  end
  always_comb comb_sum = comb_arr[2][4] ^ comb_arr[3][1];

  always_ff @(posedge clk) begin
    case (step)
      0: begin
        idx <= 3'd2;
        val <= 32'ha5a50001;
      end
      1: begin
        uu_t tmp_uu;
        // In-bounds dynamic stores across all types.
        p4[idx] <= '{default: val};
        p2[idx[1:0]] <= '{default: val};
        u4[idx] <= '{default: val};
        u2[idx[1:0]] <= '{default: int'(val)};
        ps[idx[1:0]] <= '{default: ps_t'{a: val[31:16], b: val[15:0]}};
        us[idx[1:0]] <= '{default: us_t'{a: int'(val), b: int'(val ^ 32'hff)}};
        pu[idx[1:0]] <= '{default: pu_t'(val)};
        tmp_uu.q = {val, ~val};
        uu[idx[1:0]] <= '{default: tmp_uu};
        odd17[idx[1:0]] <= '{default: val[7:0]};
        big[idx[0]] <= '{default: val};
        unaligned.rows[idx[1:0]] <= '{default: val};
        // Aligned in-bounds dynamic part-select (offset 64).
        dynvec[64 +: 256] <= row8_t'{default: 32'h11223344};
        idx <= 3'd3;
        val <= 32'h00ff00x5;
      end
      2: begin
        // Four-state X value and unaligned offset inside packed struct.
        p4[idx] <= '{default: val};
        unaligned.rows[idx[1:0]] <= '{default: val};
        // Overhanging low dynamic part-select (offset -32: writes low 224 bits).
        slice_off = -32;
        dynvec[slice_off +: 256] <= row8_t'{default: 32'hdeadbeef};
        idx <= 3'd5; // out-of-bounds for [0:3]
      end
      3: begin
        // Out-of-bounds index must be a no-op (7.4.5, 11.5.1).
        p4[idx] <= '{default: 32'hffffffff};
        // Overhanging high dynamic part-select (offset 448: writes top 64 bits).
        slice_off = 448;
        dynvec[slice_off +: 256] <= row8_t'{default: 32'hcafebabe};
        idx <= 3'bxx1; // unknown index must also be a no-op
      end
      4: begin
        p4[idx] <= '{default: 32'h99999999};
        // Unaligned in-bounds dynamic part-select (offset 3).
        slice_off = 3;
        dynvec[slice_off +: 256] <= row8_t'{default: 32'h01020304};
      end
      5: begin
        $display("P4=%h %h %h %h %h", p4[0][0], p4[2][7], p4[3][0], watched_sum, comb_sum);
        $display("P2=%h U4=%h U2=%h", p2[2][5], u4[2][6], u2[2][7]);
        $display("ST=%h %h %h %h", ps[2][4], us[2][3].b, pu[2][2].w, uu[2][1].q);
        $display("ODD=%h %h BIG=%h %h", odd17[2][0], odd17[2][16], big[0][0], big[0][255]);
        $display("UNA=%b %h %h", unaligned.flag, unaligned.rows[2][0], unaligned.rows[3][7]);
        $display("VEC=%h %h %h", dynvec[34:3], dynvec[2:0], dynvec[511:448]);
        $finish(0);
      end
    endcase
    step <= step + 1;
  end
endmodule

// CHECK: P4=00000000 a5a50001 00ff00x5 a55a00x4 a55a00x4
// CHECK: P2=a5a50001 U4=a5a50001 U2=a5a50001
// CHECK: ST=a5a50001 a5a500fe a5a50001 a5a500015a5afffe
// CHECK: ODD=01 01 BIG=a5a50001 a5a50001
// CHECK: UNA=1 a5a50001 00ff00x5
// CHECK: VEC=01020304 7 cafebabecafebabe

// TWOSTATE: P4=00000000 a5a50001 00ff0005 3cc3999d a55a0004
// TWOSTATE: P2=a5a50001 U4=a5a50001 U2=a5a50001
// TWOSTATE: ST=a5a50001 a5a500fe a5a50001 a5a500015a5afffe
// TWOSTATE: ODD=01 01 BIG=a5a50001 a5a50001
// TWOSTATE: UNA=1 a5a50001 00ff0005
// TWOSTATE: VEC=01020304 7 cafebabecafebabe
