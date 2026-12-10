---
layout: default
title: SonoNest Requirement Validation
---

<nav class="toc" markdown="1">

<p class="toc-link"><a href="./">← Back to final report</a></p>

<p class="toc-title">Contents</p>

* TOC
{:toc}

</nav>

<div class="report" markdown="1">

# Requirement Validation

## Hardware Requirement Specifications (HRS)

### HRS 02: Heart rate data received over SPI {#hrs-02}

### HRS 03: At least 1 week expected battery life for wearable {#hrs-03}

![](readme_images/ppk-20261130T024253.png)

We measured the current draw of the XIAO while it was connected to the gateway and reading heart rate data from the doppler. The graph below shows the current over a ~5 second period, which is sufficient since the XIAO transmits its data to the gateway every second. The average current draw was 2.68mA while the peak current usage draw was 10.71mA during this period.

Assuming a worst case of continuous peak current draw and 90% efficiency, our 2200mAh LiPo will allow the wearable MCU to operate for 7.7 days. Using the more realistic average current draw, this duration jumps to 30.8 days or about 1 month.

### HRS 05: BLE range at least 10m with line-of-sight {#hrs-05}

We measured the BLE RSSI reported by the gateway for a wearable at various distances up to 10m. We found that the connection did not drop out at any point while testing. The RSSI at 10m indicated significantly weaker signal than at 1m but still adequate for reliable operation of the device. The image below on the left shows our testing setup.

<div class="figure-row" markdown="1">

![BLE range test setup](readme_images/IMG_7599.jpg)

{% include rssi-chart.html %}

</div>

| Distance | RSSI readings (dBm) | Mean (dBm) |
| -------: | ------------------- | ---------: |
| 1 m | -62, -64, -61, -63, -66 | -63.2 |
| 2 m | -64, -61, -67, -68, -64 | -64.8 |
| 3 m | -77, -80, -70, -72 | -74.8 |
| 4 m | -69, -87, -72, -77 | -76.3 |
| 5 m | -72, -84, -69, -81, -76 | -76.4 |
| 6 m | -81, -78, -76, -85 | -80.0 |
| 7 m | -81, -78, -77 | -78.7 |
| 8 m | -77, -92, -84, -82 | -83.8 |
| 9 m | -90, -77, -84, -82 | -83.3 |
| 10 m | -89, -84, -87, -80 | -85.0 |

## Software Requirement Specifications (SRS)

### SRS 03: Status LED blinks while attempting to connect {#srs-03}

### SRS 04: 3 hours offline buffer with automatic sync on reconnect {#srs-04}

To validate this, we first connected the wearable to a gateway and observe the serial debug output from the wearable. The image below shows that 5 readings were waiting to be marked received by the engine, clearly indicating the connection between the wearable and engine was working. 

<div class="figure-row single" markdown="1">

![alt text](<readme_images/Screenshot From 2026-12-05 15-11-12.png>)

</div>

We then disconnected the gateway and waited 5 minutes for the buffer to start filling up. The image below shows that there were 324 readings that had not yet been confirmed by the engine (or received by the engine for that matter). The screenshots below show what the wearable debug output and the state of the patient's live FHR graph looked like.

<div class="figure-row pair" markdown="1">

![alt text](<readme_images/Screenshot From 2026-12-05 15-16-39.png>)

![alt text](<readme_images/Screenshot From 2026-12-05 15-16-45.png>)

</div>

We then reconnected the gateway and waited less than 2 minutes for the engine to ingest the data stored in the wearable's buffer. The screenshot below confirms that the buffer has emptied (only 3 readings awaiting confirmation from engine).

<div class="figure-row pair" markdown="1">

![alt text](<readme_images/Screenshot From 2026-12-05 15-18-15.png>)

![alt text](<readme_images/Screenshot From 2026-12-05 15-18-46.png>)

</div>

### SRS 05: Roaming between multiple gateways {#srs-05}

The video shows the wearable is initially connected to gateway 1 before disconnecting after it has moved too far away from the gateway. The wearable then connects to gateway 2 in the other room once it is in range.

<video class="clip" src="videos/SRS05.mp4" controls muted playsinline preload="metadata"></video>

</div>

<script src="{{ '/assets/js/toc.js' | relative_url }}" defer></script>
<script src="{{ '/assets/js/line-chart.js' | relative_url }}" defer></script>
<script src="{{ '/assets/js/figure-row.js' | relative_url }}" defer></script>
