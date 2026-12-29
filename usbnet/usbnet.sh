#!/bin/sh
# usbnet: creates the USB network (NCM) function on the MPC USB gadget and gives usb0 169.254.7.100/16.
# Started once per MPC start by usbnet.so. Idempotent. Log: /tmp/usbnet.log. Disable: touch /data/mpc-addins/usbnet/DISABLE
exec >/tmp/usbnet.log 2>&1
mkdir /tmp/usbnet.lock 2>/dev/null || { echo "already running"; exit 0; }
trap 'rmdir /tmp/usbnet.lock' EXIT
echo "start $(date)"
sleep 25
G=/sys/kernel/config/usb_gadget/standalone
i=0; while [ ! -d $G/functions ] && [ $i -lt 60 ]; do sleep 1; i=$((i+1)); done
[ -d $G/functions ] || { echo "no gadget"; exit 1; }
if [ ! -d $G/functions/ncm.usb0 ]; then
  U=$(cat $G/UDC)
  echo "" > $G/UDC
  echo 0xEF > $G/bDeviceClass; echo 2 > $G/bDeviceSubClass; echo 1 > $G/bDeviceProtocol
  mkdir $G/functions/ncm.usb0 || { [ -n "$U" ] && echo "$U" > $G/UDC; exit 1; }
  echo 02:11:22:33:44:55 > $G/functions/ncm.usb0/host_addr
  echo 02:11:22:33:44:56 > $G/functions/ncm.usb0/dev_addr
  ln -s $G/functions/ncm.usb0 $G/configs/config.1/ncm.usb0
  echo "${U:-fc000000.usb}" > $G/UDC
  sleep 3
fi
ip link set usb0 up
ip addr show usb0 | grep -q 169.254.7.100 || ip addr add 169.254.7.100/16 dev usb0
echo "done: $(cat /sys/class/udc/*/state) $(ip -o -4 addr show usb0 | awk '{print $4}')"
