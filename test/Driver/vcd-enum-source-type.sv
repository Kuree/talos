// RUN: rm -rf %t && mkdir %t && talos -O1 -fno-lto --vpi=off %s -o %t/sim
// RUN: cd %t && %t/sim
// RUN: FileCheck %s < %t/waves.vcd

// IEEE 1800-2023 Table 21-11 (lrm-2023.txt:46303) dumps int and an enum as a
// VCD integer. An enum that declares a base type is dumped as that type
// (lrm-2023.txt:46338): a 32-bit logic or bit base is a reg, while integer
// and time keep their own VCD types (21.7.2.1, lrm-2023.txt:45337). A bit
// signed [31:0] has the executable type of int but stays a reg, as a
// bit [31:0] beside an int unsigned, a longint beside a time and a logic
// signed [31:0] beside an integer do, and an unpacked array of int dumps its
// elements as integer. shortint, longint and
// byte are reg of their widths, shortreal is real, and an enum takes the
// class of the type a typedef names as its base. An input int port is a net
// (23.2.2.3, lrm-2023.txt:48375-48380) and dumps as wire; an output int port
// is a variable and dumps as integer however its actual is connected. An int
// member beside a mailbox member is an integer too; the mailbox handle has no
// Table 21-11 type, and only its declaration is matched here.

module child(input int a, output int q, input var int va,
             output logic [31:0] lq, output time t);
  assign q = a + va;
  assign lq = 32'(a);
  assign t = 64'(a);
endmodule


module top;
  typedef enum logic [31:0] {L1 = 1, L2 = 2} logic_enum_t;
  typedef enum bit [31:0] {B3 = 3, B4 = 4} bit_enum_t;
  typedef enum int {I5 = 5, I6 = 6} int_enum_t;
  typedef enum integer {G7 = 7, G8 = 8} integer_enum_t;
  typedef enum time {T9 = 9, T10 = 10} time_enum_t;
  typedef enum {D11 = 11, D12 = 12} default_enum_t;
  typedef enum shortint {S13 = 13, S14 = 14} shortint_enum_t;
  typedef enum byte {Y15 = 15, Y16 = 16} byte_enum_t;
  typedef enum longint {N17 = 17, N18 = 18} longint_enum_t;
  typedef int int_alias_t;
  typedef logic [31:0] word_alias_t;
  typedef enum int_alias_t {A19 = 19, A20 = 20} int_alias_enum_t;
  typedef enum word_alias_t {W21 = 21, W22 = 22} word_alias_enum_t;
  logic_enum_t logic_base = L1;
  bit_enum_t bit_base = B3;
  int_enum_t int_base = I5;
  integer_enum_t integer_base = G7;
  time_enum_t time_base = T9;
  default_enum_t default_base = D11;
  shortint_enum_t shortint_base = S13;
  byte_enum_t byte_base = Y15;
  longint_enum_t longint_base = N17;
  int_alias_enum_t int_alias_base = A19;
  word_alias_enum_t word_alias_base = W21;
  bit signed [31:0] signed_bits = 23;
  bit [31:0] unsigned_bits = 43;
  int unsigned unsigned_int = 43;
  int pair [0:1] = '{24, 25};
  shortint short_value = 26;
  longint long_value = 27;
  byte byte_value = 28;
  shortreal short_real = 1.5;
  time time_value = 29;
  longint time_partner = 29;
  integer integer_value = 30;
  logic signed [31:0] integer_partner = 30;
  logic [7:0] narrow = 31;
  bit [3:0] nibble = 5;
  int a = 40;
  logic [63:0] wide;
  wire [31:0] w;
  logic [15:0] hi, lo;
  int from_logic;
  time tt;
  logic [63:0] tl;
  struct {int count; mailbox #(int) box;} boxed;
  child c(.a(a), .q(wide[47:16]), .va(a), .lq(from_logic), .t(tt));
  child d(.a(a), .q(w), .va(a), .lq(), .t(tl));
  child e(.a(a), .q({hi, lo}), .va(a), .lq(), .t());
  initial begin
    boxed.count = 50;
    $dumpfile("waves.vcd");
    $dumpvars(0, top);
    #1 logic_base = L2;
    bit_base = B4;
    int_base = I6;
    integer_base = G8;
    time_base = T10;
    default_base = D12;
    shortint_base = S14;
    byte_base = Y16;
    longint_base = N18;
    int_alias_base = A20;
    word_alias_base = W22;
    signed_bits = -1;
    unsigned_bits = 44;
    unsigned_int = 45;
    pair[1] = 32;
    short_value = -2;
    long_value = -3;
    byte_value = -4;
    short_real = 2.5;
    time_value = 33;
    time_partner = 34;
    integer_value = 35;
    integer_partner = -5;
    narrow = 36;
    nibble = 6;
    a = 41;
    boxed.count = 51;
    #1 $finish;
  end
endmodule

// The children declare in name order before the parent's variables.
// CHECK: $scope module top $end
// CHECK-NEXT: $scope module c $end
// CHECK-NEXT: $var wire 32 [[A:[^ ]+]] a [31:0] $end
// CHECK-NEXT: $var reg 32 [[A]] lq [31:0] $end
// CHECK-NEXT: $var integer 32 [[Q:[^ ]+]] q [31:0] $end
// CHECK-NEXT: $var time 64 [[T:[^ ]+]] t [63:0] $end
// CHECK-NEXT: $var integer 32 [[A]] va [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $scope module d $end
// CHECK-NEXT: $var wire 32 [[A]] a [31:0] $end
// CHECK-NEXT: $var reg 32 [[A]] lq [31:0] $end
// CHECK-NEXT: $var integer 32 [[Q]] q [31:0] $end
// CHECK-NEXT: $var time 64 [[T]] t [63:0] $end
// CHECK-NEXT: $var integer 32 [[A]] va [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $scope module e $end
// CHECK-NEXT: $var wire 32 [[A]] a [31:0] $end
// CHECK-NEXT: $var reg 32 [[A]] lq [31:0] $end
// CHECK-NEXT: $var integer 32 [[Q]] q [31:0] $end
// CHECK-NEXT: $var time 64 [[T]] t [63:0] $end
// CHECK-NEXT: $var integer 32 [[A]] va [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $var integer 32 [[A]] a [31:0] $end
// CHECK-NEXT: $var reg 32 [[BIT:[^ ]+]] bit_base [31:0] $end
// CHECK-NEXT: $scope fork boxed $end
// CHECK-NEXT: $var integer 32 [[BOXED:[^ ]+]] count [31:0] $end
// CHECK-NEXT: $var {{.*}} box {{.*}}$end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $var reg 8 [[BYTEBASE:[^ ]+]] byte_base [7:0] $end
// CHECK-NEXT: $var reg 8 [[BYTE:[^ ]+]] byte_value [7:0] $end
// CHECK-NEXT: $var integer 32 [[DEFAULT:[^ ]+]] default_base [31:0] $end
// CHECK-NEXT: $var integer 32 [[A]] from_logic [31:0] $end
// CHECK-NEXT: $var reg 16 [[HI:[^ ]+]] hi [15:0] $end
// CHECK-NEXT: $var integer 32 [[INTALIAS:[^ ]+]] int_alias_base [31:0] $end
// CHECK-NEXT: $var integer 32 [[INT:[^ ]+]] int_base [31:0] $end
// CHECK-NEXT: $var integer 32 [[INTEGER:[^ ]+]] integer_base [31:0] $end
// CHECK-NEXT: $var reg 32 [[IPARTNER:[^ ]+]] integer_partner [31:0] $end
// CHECK-NEXT: $var integer 32 [[IVALUE:[^ ]+]] integer_value [31:0] $end
// CHECK-NEXT: $var reg 16 [[LO:[^ ]+]] lo [15:0] $end
// CHECK-NEXT: $var reg 32 [[LOGIC:[^ ]+]] logic_base [31:0] $end
// CHECK-NEXT: $var reg 64 [[LONG:[^ ]+]] long_value [63:0] $end
// CHECK-NEXT: $var reg 64 [[LONGBASE:[^ ]+]] longint_base [63:0] $end
// CHECK-NEXT: $var reg 8 [[NARROW:[^ ]+]] narrow [7:0] $end
// CHECK-NEXT: $var reg 4 [[NIBBLE:[^ ]+]] nibble [3:0] $end
// CHECK-NEXT: $var integer 32 [[PAIR0:[^ ]+]] pair[0] [31:0] $end
// CHECK-NEXT: $var integer 32 [[PAIR1:[^ ]+]] pair[1] [31:0] $end
// CHECK-NEXT: $var real 32 [[SHORTREAL:[^ ]+]] short_real $end
// CHECK-NEXT: $var reg 16 [[SHORT:[^ ]+]] short_value [15:0] $end
// CHECK-NEXT: $var reg 16 [[SHORTBASE:[^ ]+]] shortint_base [15:0] $end
// CHECK-NEXT: $var reg 32 [[SIGNED:[^ ]+]] signed_bits [31:0] $end
// CHECK-NEXT: $var time 64 [[TIME:[^ ]+]] time_base [63:0] $end
// CHECK-NEXT: $var reg 64 [[TPARTNER:[^ ]+]] time_partner [63:0] $end
// CHECK-NEXT: $var time 64 [[TVALUE:[^ ]+]] time_value [63:0] $end
// CHECK-NEXT: $var reg 64 [[T]] tl [63:0] $end
// CHECK-NEXT: $var time 64 [[T]] tt [63:0] $end
// CHECK-NEXT: $var reg 32 [[UBITS:[^ ]+]] unsigned_bits [31:0] $end
// CHECK-NEXT: $var integer 32 [[UINT:[^ ]+]] unsigned_int [31:0] $end
// CHECK-NEXT: $var wire 32 [[Q]] w [31:0] $end
// CHECK-NEXT: $var reg 64 [[WIDE:[^ ]+]] wide [63:0] $end
// CHECK-NEXT: $var reg 32 [[WORDALIAS:[^ ]+]] word_alias_base [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $enddefinitions $end
// CHECK-NEXT: #0
// CHECK-NEXT: $dumpvars
// CHECK-DAG: {{^}}b101000 [[A]]{{$}}
// CHECK-DAG: {{^}}b11 [[BIT]]{{$}}
// CHECK-DAG: {{^}}b110010 [[BOXED]]{{$}}
// CHECK-DAG: {{^}}b1111 [[BYTEBASE]]{{$}}
// CHECK-DAG: {{^}}b11100 [[BYTE]]{{$}}
// CHECK-DAG: {{^}}b1011 [[DEFAULT]]{{$}}
// CHECK-DAG: {{^}}b0 [[HI]]{{$}}
// CHECK-DAG: {{^}}b10011 [[INTALIAS]]{{$}}
// CHECK-DAG: {{^}}b101 [[INT]]{{$}}
// CHECK-DAG: {{^}}b111 [[INTEGER]]{{$}}
// CHECK-DAG: {{^}}b11110 [[IPARTNER]]{{$}}
// CHECK-DAG: {{^}}b11110 [[IVALUE]]{{$}}
// CHECK-DAG: {{^}}b1010000 [[LO]]{{$}}
// CHECK-DAG: {{^}}b1 [[LOGIC]]{{$}}
// CHECK-DAG: {{^}}b11011 [[LONG]]{{$}}
// CHECK-DAG: {{^}}b10001 [[LONGBASE]]{{$}}
// CHECK-DAG: {{^}}b11111 [[NARROW]]{{$}}
// CHECK-DAG: {{^}}b101 [[NIBBLE]]{{$}}
// CHECK-DAG: {{^}}b11000 [[PAIR0]]{{$}}
// CHECK-DAG: {{^}}b11001 [[PAIR1]]{{$}}
// CHECK-DAG: {{^}}r1.5 [[SHORTREAL]]{{$}}
// CHECK-DAG: {{^}}b11010 [[SHORT]]{{$}}
// CHECK-DAG: {{^}}b1101 [[SHORTBASE]]{{$}}
// CHECK-DAG: {{^}}b10111 [[SIGNED]]{{$}}
// CHECK-DAG: {{^}}b1001 [[TIME]]{{$}}
// CHECK-DAG: {{^}}b11101 [[TPARTNER]]{{$}}
// CHECK-DAG: {{^}}b11101 [[TVALUE]]{{$}}
// CHECK-DAG: {{^}}b101000 [[T]]{{$}}
// CHECK-DAG: {{^}}b1010000 [[Q]]{{$}}
// CHECK-DAG: {{^}}b101011 [[UBITS]]{{$}}
// CHECK-DAG: {{^}}b101011 [[UINT]]{{$}}
// CHECK-DAG: {{^}}bx{{(0{25})}}1010000{{(x{16})}} [[WIDE]]{{$}}
// CHECK-DAG: {{^}}b10101 [[WORDALIAS]]{{$}}
// CHECK: {{^}}$end
// CHECK-NEXT: #1
// CHECK-DAG: {{^}}b101001 [[A]]{{$}}
// CHECK-DAG: {{^}}b100 [[BIT]]{{$}}
// CHECK-DAG: {{^}}b110011 [[BOXED]]{{$}}
// CHECK-DAG: {{^}}b10000 [[BYTEBASE]]{{$}}
// CHECK-DAG: {{^}}b11111100 [[BYTE]]{{$}}
// CHECK-DAG: {{^}}b1100 [[DEFAULT]]{{$}}
// CHECK-DAG: {{^}}b10100 [[INTALIAS]]{{$}}
// CHECK-DAG: {{^}}b110 [[INT]]{{$}}
// CHECK-DAG: {{^}}b1000 [[INTEGER]]{{$}}
// CHECK-DAG: {{^}}b11111111111111111111111111111011 [[IPARTNER]]{{$}}
// CHECK-DAG: {{^}}b100011 [[IVALUE]]{{$}}
// CHECK-DAG: {{^}}b1010010 [[LO]]{{$}}
// CHECK-DAG: {{^}}b10 [[LOGIC]]{{$}}
// CHECK-DAG: {{^}}b{{(1{62})}}01 [[LONG]]{{$}}
// CHECK-DAG: {{^}}b10010 [[LONGBASE]]{{$}}
// CHECK-DAG: {{^}}b100100 [[NARROW]]{{$}}
// CHECK-DAG: {{^}}b110 [[NIBBLE]]{{$}}
// CHECK-DAG: {{^}}b100000 [[PAIR1]]{{$}}
// CHECK-DAG: {{^}}r2.5 [[SHORTREAL]]{{$}}
// CHECK-DAG: {{^}}b1111111111111110 [[SHORT]]{{$}}
// CHECK-DAG: {{^}}b1110 [[SHORTBASE]]{{$}}
// CHECK-DAG: {{^}}b11111111111111111111111111111111 [[SIGNED]]{{$}}
// CHECK-DAG: {{^}}b1010 [[TIME]]{{$}}
// CHECK-DAG: {{^}}b100010 [[TPARTNER]]{{$}}
// CHECK-DAG: {{^}}b100001 [[TVALUE]]{{$}}
// CHECK-DAG: {{^}}b101001 [[T]]{{$}}
// CHECK-DAG: {{^}}b1010010 [[Q]]{{$}}
// CHECK-DAG: {{^}}b101100 [[UBITS]]{{$}}
// CHECK-DAG: {{^}}b101101 [[UINT]]{{$}}
// CHECK-DAG: {{^}}bx{{(0{25})}}1010010{{(x{16})}} [[WIDE]]{{$}}
// CHECK-DAG: {{^}}b10110 [[WORDALIAS]]{{$}}
// CHECK-NOT: [[PAIR0]]{{$}}
