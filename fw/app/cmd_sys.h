/*
 * The text commands both boards have (docs/development.md, "Text commands"), for the tables of cmd_iron.c and
 * cmd_station.c: the identity, the state of the image and its reset, memory, the log ring and the fault record.
 */

#ifndef CMD_SYS_H
#define CMD_SYS_H

#include "../common/scpi.h"

#define CMD_READ_MAX        1024u                   /* the longest :MEM:READ?, the log ring's size too */
#define CMD_REPLY_SIZE      (CMD_READ_MAX + 64u)    /* a transport's reply text: that block, its header, ;:SYST:ERR? and the LF */

/* The table entries, in the order the table wants them. */
#define CMD_SYS_IDN         { "*IDN?", cmd_sys_idn, 0 }
#define CMD_SYS_ERR         { "SYST:ERR?", scpi_cmd_syst_err, 0 }
#define CMD_SYS_OTHER       { "SYST:INFO?", cmd_sys_info, 0 }, \
                            { "SYST:RES", cmd_sys_reset, 0 }, \
                            { "MEM:READ?", cmd_sys_mem_read, 0 }, \
                            { "MEM:WRIT", cmd_sys_mem_write, 0 }, \
                            { "LOG?", cmd_sys_log, 0 }, \
                            { "LOG:ALL?", cmd_sys_log, 1 }, \
                            { "SYST:FAUL?", cmd_sys_fault, 0 }, \
                            { "SYST:FAUL:CLE", cmd_sys_fault_clear, 0 }

/* *IDN?: OpenWare,TS1C-IRON or TS1C-STATION,<the MAC, 12 hex digits>,<the version string>. */
void cmd_sys_idn(struct scpi *s);

/* :SYST:INFO?: MODE=APP,IMAGE_ID=<the image id>,RESET=software|power|watchdog|pin|wake (the last reset's flag). */
void cmd_sys_info(struct scpi *s);

/* :SYST:RES [LOAD]: a reset once the line's replies are out (cmd_sys_poll()); LOAD stays in the loader. */
void cmd_sys_reset(struct scpi *s);

/* :MEM:READ? <addr>,<len>: len (at most CMD_READ_MAX) bytes from any address, a block. */
void cmd_sys_mem_read(struct scpi *s);

/* :MEM:WRIT <addr>,<block>: RAM or peripheral registers but the flash controller (board_poke()), -222 elsewhere. */
void cmd_sys_mem_write(struct scpi *s);

/*
 * :LOG? (arg 0): the log ring's whole lines since the last :LOG? (noinit.log_read, which survives resets), as a block;
 * the lines overwritten since are lost, and what of a line is left at the start is not given. It moves noinit.log_read
 * to the end of what it gives.
 * :LOG:ALL? (arg 1): the ring's whole lines; noinit.log_read stays.
 */
void cmd_sys_log(struct scpi *s);

/* :SYST:FAUL?: empty with no fault recorded, else IPSR,IMAGE_ID,SP,R0..R3,R12,LR,PC,XPSR as NAME=0x<8 hex digits>. */
void cmd_sys_fault(struct scpi *s);

/* :SYST:FAUL:CLE: the fault record forgotten. */
void cmd_sys_fault_clear(struct scpi *s);

/* Call from the main loop: the reset :SYST:RES asked for, once the reply text of its session is sent. */
void cmd_sys_poll(void);

#endif
