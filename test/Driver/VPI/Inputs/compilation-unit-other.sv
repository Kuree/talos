package p;
  int same;
  int imported;
endpackage

`ifdef JOIN_UNITS
  int other;
`else
  int same;
  parameter int WHICH = 22;
  typedef enum int {THERE = 2} Word;
`endif
