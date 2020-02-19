#ifndef __VIRTIO_WIFI_H
#define __VIRTIO_WIFI_H
struct virtio_wifi_config {
  /* The config defining mac address */
  __u8 mac[ETH_ALEN];
  /* Default maximum transmit unit advice */
  __u16 mtu;

} __attribute__((packed));
#endif /* __MAC80211_HWSIM_H */