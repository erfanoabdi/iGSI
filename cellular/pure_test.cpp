// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdio.h>

#include "pure.h"

using namespace igsi::cellular;

int main() {
    assert(networkType(14) == 6 && networkType(19) == 9 && networkType(20) == 10);
    assert(networkType(3) == 4 && networkType(16) == 2 && networkType(18) == 0 &&
           networkType(0) == 0);

    Signal s;
    assert(bars(14, s) == 0);
    s.lte = 90;
    assert(bars(14, s) == 4);
    s.lte = 120;
    assert(bars(14, s) == 1);
    s.lte = 140;
    assert(bars(14, s) == 0);
    s = {};
    s.nr = 85;
    assert(bars(20, s) == 2);
    s = {};
    s.gsm = 31;
    s.lte = 130;  // a stale LTE reading does not count on GSM
    assert(bars(16, s) == 4);
    s = {};
    s.wcdma = 30;  // -90 dBm
    assert(bars(3, s) == 3);

    assert(dataSlot({false, false}, 0) == -1 && dataSlot({true, false}, 0) == 0 &&
           dataSlot({false, true}, 0) == 1);
    assert(dataSlot({true, true}, 0) == 0);  // the first line, unless one is chosen
    assert(dataSlot({true, true}, 2) == 1 && dataSlot({true, false}, 2) == -1);

    // iOS's data line holds with no connection open.
    assert(wantedSlot({true, true}, 0, false, 0, -1) == 0);
    assert(wantedSlot({true, true}, 0, false, 0, 1) == 1);
    assert(wantedSlot({true, false}, 0, false, 0, 1) == -1);
    assert(wantedSlot({true, true}, 1, false, 0, 1) == 0);
    assert(wantedSlot({true, true}, 1, true, 1, 0) == 1);
    // Until iOS says, data is on; roaming only with the property, or a connection iOS asked
    // for while roaming.
    assert(dataAllowed({}, false, false, false, false));
    assert(!dataAllowed(false, true, true, true, false));
    assert(!dataAllowed({}, false, false, false, true));
    assert(!dataAllowed(true, true, false, false, true) && dataAllowed(true, true, true, false, true));
    assert(!dataAllowed(true, false, true, false, true) && dataAllowed({}, false, false, true, true));
    Readings r;
    int rssi = 0, rsrp = 0, rsrq = 0;
    strengths(14, r, &rssi, &rsrp, &rsrq);
    assert(rssi == 0 && rsrp == 0 && rsrq == 0);  // nothing known
    r.signal.lte = 100;
    r.signal.nr = 80;
    r.rsrq = 11;
    r.lteAsu = 20;
    r.gsmAsu = 10;
    r.wcdmaAsu = 5;
    strengths(14, r, &rssi, &rsrp, &rsrq);
    assert(rsrp == -100 && rsrq == -11 && rssi == -73);
    strengths(20, r, &rssi, &rsrp, &rsrq);
    assert(rsrp == -80 && rssi == -103);
    strengths(16, r, &rssi, &rsrp, &rsrq);
    assert(rssi == -93);
    assert(accessNetwork(20) == 6 && accessNetwork(19) == 3 && accessNetwork(16) == 1 &&
           accessNetwork(3) == 2);

    assert(words("").empty() && words("  ").empty());
    assert(words(" 192.0.2.1  192.0.2.2 ") == std::vector<std::string>({"192.0.2.1", "192.0.2.2"}));

    DataCall c;
    assert(setAddresses({"2001:db8::2/64", "192.0.2.2/30"}, {"fe80::1", "0.0.0.0", "192.0.2.1"},
                        {"2001:db8::53", "192.0.2.53", "0.0.0.0"}, &c));
    assert(c.address == "192.0.2.2" && c.prefix == 30 && c.gateway == "192.0.2.1");
    assert(c.dns == std::vector<std::string>({"192.0.2.53"}));
    c = {};
    assert(setAddresses({"192.0.2.2"}, {"192.0.2.1/32"}, {}, &c));
    assert(c.prefix == 32 && c.gateway == "192.0.2.1" && c.dns.empty());
    c = {};
    assert(!setAddresses({"2001:db8::2/64"}, {}, {}, &c));

    char name[61];
    putCarrier(std::string(59, 'a') + "\xc3\xa9", name);
    assert(strlen(name) == 59);
    putCarrier("Example", name);
    assert(std::string(name) == "Example");

    const auto apns = parseApns(R"(<apns version="8">
        <!-- <apn mcc="001" mnc="01" apn="old" type="default" /> -->
        <apn mcc="001" mnc="01" apn="ims" type="ims" />
        <apn mcc="001" mnc="01" apn="virtual" type="default" mvno_type="spn" />
        <apn mcc="001" mnc="01" apn="six" type="default" protocol="IPV6" />
        <apn
            mcc="001" mnc="01" carrier="A &amp; B" apn="web" user="u" password="p>q"
            type="default,supl" protocol="IPV4V6" />
        <apn mcc="001" mnc="010" apn="three" type="default" />
    </apns>)");
    assert(apns.size() == 5);
    assert(apns[3].at("carrier") == "A & B");
    Apn a;
    assert(selectApn(apns, "001019", &a));
    assert(a.apn == "web" && a.password == "p>q" && a.auth == 3 && a.ipv6);
    assert(selectApn(apns, "001010", &a) && a.apn == "three" && !a.ipv6 && a.auth == 0);
    assert(!selectApn(apns, "99999", &a));
    for (int state = 0; state <= 3; state++) assert(callHasSound(state));
    assert(!callHasSound(4) && !callHasSound(5) && !callHasSound(6));
    puts("OK");
    return 0;
}
