#pragma once
/* First four bytes at 0x10 in LCD-capable SRAM algorithms. */
enum LcdStage {
  LCD_NONE,
  LCD_READ,
  LCD_BACKUP_A,
  LCD_BACKUP_B,
  LCD_CHECK,
  LCD_ERASE,
  LCD_WRITE,
  LCD_VERIFY,
  LCD_ERROR
};
#ifdef DCT3_LCD
void lcd_show(unsigned completed, unsigned stage);
#endif
