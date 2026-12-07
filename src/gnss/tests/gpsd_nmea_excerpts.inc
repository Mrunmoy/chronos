// SPDX-License-Identifier: BSD-2-Clause
//
// Short NMEA excerpts copied verbatim from the GPSD project (https://gitlab.com/gpsd/gpsd,
// commit 9d47b43822a3e71c837d469bdad9552a61123dac, 2026-12-06): test/daemon/<file>.log
// regression captures and www/NMEA.adoc examples.
//
// Copyright the GPSD project. Redistribution and use in source and binary forms, with or
// without modification, are permitted provided that the following conditions are met:
// 1. Redistributions of source code must retain the above copyright notice, this list of
//    conditions and the following disclaimer.
// 2. Redistributions in binary form must reproduce the above copyright notice, this list of
//    conditions and the following disclaimer in the documentation and/or other materials
//    provided with the distribution.
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS
// OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
// COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
// EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
// HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR
// TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
// SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
// Expected outcomes are Chronos's own decisions (see nmea.hpp), not gpsd's.

// {source, sentence, expected parse result}
inline constexpr gpsd_excerpt k_gpsd_excerpts[] = {
    // april6_2019.log (Telit HE910 after the 2019-04-06 week rollover)
    {"april6_2019.log", "$GPRMC,,V,,,,,,,,,,N*53", errc::ok},
    {"april6_2019.log", "$GPRMC,000231.099,A,4829.0005,N,00022.0015,E,0.15,212.28,2208-1,,,A*73",
     errc::malformed},
    {"april6_2019.log", "$GPRMC,000231.42,A,4829.0005,N,00022.0016,E,0.16,212.28,220899,,,A*59",
     errc::ok},
    // ublox-8.log
    {"ublox-8.log", "$GNRMC,000942.00,A,4404.13401,N,12118.85633,W,0.041,,100117,,,A*73",
     errc::ok},
    // ublox-f9p-hpnmea.log (NMEA 4.1 nav status field)
    {"ublox-f9p-hpnmea.log",
     "$GNRMC,014500.00,A,4404.1306024,N,12118.8446777,W,0.013,,231221,,,D,V*04", errc::ok},
    // telit-pls83-w.log (Galileo talker)
    {"telit-pls83-w.log",
     "$GARMC,043539.00,A,4333.190206,N,00127.618380,E,0.0,,040925,1.7,W,A,V*6D", errc::ok},
    {"telit-pls83-w.log",
     "$GAGGA,043539.00,4333.190206,N,00127.618380,E,1,01,1.3,250.8,M,50.0,M,,*77", errc::ok},
    // beidou-bd.log (SiRF-TriG, no fix, BD talker)
    {"beidou-bd.log", "$GNRMC,074150.799,V,,,,,,,250215,,,N*52", errc::ok},
    {"beidou-bd.log", "$GNGGA,074150.799,,,,,0,00,,,M,0.0,M,,0000,*64", errc::ok},
    {"beidou-bd.log", "$BDGSA,A,1,,,,,,,,,,,,,,,,*23", errc::ok},
    // beidou-gb.log
    {"beidou-gb.log", "$GNGSA,A,3,22,18,14,12,31,24,,,,,,,2.5,1.2,2.2*23", errc::ok},
    // ch-4711.log (GLONASS talker)
    {"ch-4711.log", "$GLRMC,135654.997,A,5543.0328,N,03724.7197,E,00.00,129.5,051209,,,A*71",
     errc::ok},
    // ericsson-gru04-02-70sec.log (ZDA without zone)
    {"ericsson-gru04-02-70sec.log", "$GNZDA,213712.000,12,02,2026,,*4B", errc::ok},
    // ac12.log
    {"ac12.log", "$GPZDA,193223.00,23,12,2007,00,00*69", errc::ok},
    {"ac12.log", "$GPRMC,193221.00,A,2037.7279,N,08704.0848,W,00.1,201.8,231207,01,W,A*2D",
     errc::ok},
    // GPSmap-76S.log
    {"GPSmap-76S.log", "$GPGSA,A,3,03,07,08,11,13,16,19,23,24,28,,,3.6,2.0,3.0*3A", errc::ok},
    // bundg_zeus_9.log (GGA without fraction; non-GNSS talker)
    {"bundg_zeus_9.log", "$GPGGA,094736,5251.0094,N,00518.8172,E,1,12,0.60,-4,M,46.8,M,,*4B",
     errc::ok},
    {"bundg_zeus_9.log", "$SDDPT,5.3,0.4,*79", errc::not_supported},
    // www/NMEA.adoc examples
    {"NMEA.adoc", "$GNGGA,001043.00,4404.14036,N,12118.85961,W,1,12,0.98,1113.0,M,-21.3,M*47",
     errc::ok},
    {"NMEA.adoc", "$GNGSA,A,3,80,71,73,79,69,,,,,,,,1.83,1.09,1.47*17", errc::ok},
    {"NMEA.adoc", "$GPZDA,160012.71,11,03,2004,-1,00*7D", errc::ok},
};
