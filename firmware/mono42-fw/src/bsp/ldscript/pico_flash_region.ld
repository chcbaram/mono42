/* 앱 자리 (02-memory-map, 42): 0x040000 의 4 KB 는 TAG (tools/mkapp.py), 이미지는 0x041000 부터 슬롯 (0x320000) 앞까지.
 * 부트로더 (mono42-boot) 가 TAG 를 보고 이 주소로 점프한다. 넘으면 링크가 멈춘다 */
FLASH(rx) : ORIGIN = 0x10041000, LENGTH = 0x2DF000
