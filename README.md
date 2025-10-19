# RaceConnectSocket

`RaceConnectSocket` or `rcs` which takes hostnames and ips has arguments and will spawn threads to concurrenctly connects to all them, keeping the first successful connection and then pipe bytes through stdin/stdout.

It is written in C using [cosmopolitan libc](https://github.com/jart/cosmopolitan), some of the reason listed here:
- Run on all major oses with one binary
- Static binary
- Easy 'C' development thanks to sane api defaults
- Debug enviroment included
