# Using the camera from your home network

The camera opens its own Wi-Fi network, so a computer that joins it loses its
internet connection. A spare router solves that: its Wi-Fi joins the camera, a
cable connects it to your network, and it forwards three ports.

    computer --- home network ---cable--- router ~~~Wi-Fi~~~ camera
                                          forwards TCP 55740-55742
                                          to 192.168.0.1

Then start the tool with the address of the router in your network:

    FCWT_CAMERA_IP=192.168.1.2 ./build/tool/fuji_cam_wifi_tool serve

| Router | State |
| --- | --- |
| OpenWrt | Used with an X-T100, a TL-WR741ND v4 and OpenWrt 18.06: 60 frames/s, 14 Mbit/s |
| MikroTik | **Not tested**, please report |
| DD-WRT | **Not tested**, please report |

## What every setup needs

- **A 2.4 GHz radio used for nothing else.** A single radio cannot reliably join
  the camera and your home Wi-Fi at the same time, therefore the cable.
- **No DHCP server on the router.** Your network already has one. Turn it off
  before you plug in the cable.
- **Ignore the default route and DNS of the camera.** It has no internet.
- **Keep the default route to your home router.** Otherwise the router cannot
  answer computers in other subnets or in a VPN.
- **Masquerade towards the camera**, which only knows its own network.
- **Your home network must not contain 192.168.0.1.** The camera always uses this
  address and it cannot be changed. The camera also hands out addresses with the
  netmask 255.255.0.0, which overlaps with other 192.168.x.0/24 networks. That
  works because the more specific route wins.

Wireless communication still has to be started on the camera every time. Stop
phones and computers from joining the camera automatically, or they may take the
connection first.

## OpenWrt

Set up the LAN side first and make sure that you can still reach the router. For
example as a DHCP client, look up its new address in your home router:

    uci set network.lan.proto='dhcp'
    uci -q delete network.lan.ipaddr
    uci -q delete network.lan.netmask
    uci set dhcp.lan.ignore='1'
    uci set dhcp.lan.dhcpv6='disabled'
    uci set dhcp.lan.ra='disabled'
    uci commit

Connect a LAN port, not WAN, to your network and reboot. Then add the camera.
`radio0` has to be the 2.4 GHz radio, and `src_ip` your network:

    # client of the camera's network
    uci set network.camera='interface'
    uci set network.camera.proto='dhcp'
    uci set network.camera.defaultroute='0'
    uci set network.camera.peerdns='0'

    uci set wireless.radio0.disabled='0'
    uci set wireless.camera='wifi-iface'
    uci set wireless.camera.device='radio0'
    uci set wireless.camera.mode='sta'
    uci set wireless.camera.network='camera'
    uci set wireless.camera.ssid='FUJIFILM-X-T100-ABCD'
    uci set wireless.camera.encryption='none'

    # the camera must not reach anything
    uci set firewall.camera='zone'
    uci set firewall.camera.name='camera'
    uci set firewall.camera.network='camera'
    uci set firewall.camera.input='REJECT'
    uci set firewall.camera.output='ACCEPT'
    uci set firewall.camera.forward='REJECT'
    uci set firewall.camera.masq='1'

    uci set firewall.camera_dhcp='rule'
    uci set firewall.camera_dhcp.name='Allow-Camera-DHCP'
    uci set firewall.camera_dhcp.src='camera'
    uci set firewall.camera_dhcp.proto='udp'
    uci set firewall.camera_dhcp.dest_port='68'
    uci set firewall.camera_dhcp.family='ipv4'
    uci set firewall.camera_dhcp.target='ACCEPT'

    uci set firewall.camera_ports='redirect'
    uci set firewall.camera_ports.name='Camera'
    uci set firewall.camera_ports.target='DNAT'
    uci set firewall.camera_ports.family='ipv4'
    uci set firewall.camera_ports.proto='tcp'
    uci set firewall.camera_ports.src='lan'
    uci set firewall.camera_ports.src_ip='192.168.1.0/24'
    uci set firewall.camera_ports.src_dport='55740-55742'
    uci set firewall.camera_ports.dest='camera'
    uci set firewall.camera_ports.dest_ip='192.168.0.1'
    uci set firewall.camera_ports.reflection='0'

    uci commit
    reboot

Remove other networks of the same radio, an access point disturbs the search for
the camera. Check the connection with `iw dev` and `ifstatus camera`.

## MikroTik

Not tested. The router needs a fixed or DHCP address on `bridge` and no DHCP
server there. For the `wireless` package, with `wlan1` as the 2.4 GHz radio:

    /interface bridge port remove [find interface=wlan1]
    /interface wireless security-profiles add name=camera mode=none
    /interface wireless set wlan1 mode=station band=2ghz-b/g/n scan-list=default \
        ssid="FUJIFILM-X-T100-ABCD" security-profile=camera disabled=no

Newer devices with the `wifi` package:

    /interface bridge port remove [find interface=wifi1]
    /interface wifi set wifi1 configuration.mode=station \
        configuration.ssid="FUJIFILM-X-T100-ABCD" security.authentication-types="" disabled=no

Then for both, with the name of the radio you use:

    /ip dhcp-client add interface=wlan1 add-default-route=no use-peer-dns=no \
        use-peer-ntp=no disabled=no
    /ip firewall nat add chain=dstnat in-interface=bridge src-address=192.168.1.0/24 \
        dst-address-type=local protocol=tcp dst-port=55740-55742 \
        action=dst-nat to-addresses=192.168.0.1
    /ip firewall nat add chain=srcnat out-interface=wlan1 action=masquerade
    /ip firewall filter add chain=input in-interface=wlan1 connection-state=new action=drop
    /ip firewall filter add chain=forward in-interface=wlan1 connection-state=new action=drop

Rules are processed in order, move these up if an existing rule matches first.

## DD-WRT

Not tested.

1. Wireless, Basic Settings: mode *Client*, the SSID of the camera, no security.
   The Wi-Fi becomes the WAN side.
2. Setup, Basic Setup: connection type *DHCP*, a free address of your network as
   the local IP address, DHCP server disabled.
3. Connect a LAN port to your network.
4. The port forwarding page only works from WAN to LAN, this is the opposite.
   Save this as firewall script in Administration, Commands:

       LAN=$(nvram get lan_ipaddr)
       WAN=$(get_wanface)
       iptables -t nat -I PREROUTING -i br0 -d $LAN -p tcp --dport 55740:55742 \
           -j DNAT --to-destination 192.168.0.1
       iptables -I FORWARD -i br0 -o $WAN -d 192.168.0.1 -p tcp --dport 55740:55742 -j ACCEPT
       iptables -t nat -I POSTROUTING -o $WAN -j MASQUERADE

DD-WRT probably takes its default route from the camera, then only computers in
the same subnet can use this. OpenWrt is the better choice if the router supports both.

## From anywhere

**Never forward these ports from the internet.** The camera has no password,
anybody who reaches it can control it and copy the pictures. Use one of these:

- A VPN into your home network, for example WireGuard on the home router. Add its
  address range to the allowed sources above.
- Run `serve` on a computer at home and forward the web interface with SSH. It
  needs less bandwidth on the way and keeps working if your connection drops:

      ssh -L 8899:127.0.0.1:8899 home-computer

  Then open http://127.0.0.1:8899/ on your computer. Use the same port on both
  sides, the web interface rejects other addresses.

For longer sessions replace the battery with a DC coupler. The X-T100 does not
charge over USB while it is switched on.

## Problems

- **Connection refused:** the source address is not allowed in the forwarding
  rule, or the camera is not ready yet. The tool keeps trying.
- **Network is unreachable:** the router has no connection to the camera. Is its
  wireless communication still active?
- **Timeout:** the router cannot answer, check its default route.
