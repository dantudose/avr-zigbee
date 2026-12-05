/* host stand-in for src/boards/board.h */
#ifndef SPARROW_BOARD_H
#define SPARROW_BOARD_H
static inline void led_on(void) {}
static inline void led_off(void) {}
static inline unsigned char led_is_on(void) { return 0; }
#endif
