/* 부트로더 자리 = 플래시 처음 256 KB (02-memory-map, MONO42_FLASH_APP_OFS). 넘으면 링크가 멈춘다 */
FLASH(rx) : ORIGIN = 0x10000000, LENGTH = 256K
