# ESE5180: IoT Venture

**Team Number: 10**

**Team Name: Sonic Squad**

| Team Member Name  | Email Address                  |
| ----------------- | ------------------------------ |
| Harita Trivedi    | haritant@engineering.upenn.edu |
| Cameron Shaw      | cshaw1@engineering.upenn.edu   |
| Praise Ndlovu     | praisen@engineering.upenn.edu  |
| Anjali Jathavedam | apjath@engineering.upenn.edu   |

**GitHub Repository URL: https://github.com/ese5180/sonic_squad**

## Concept Development

### Product Function

We are creating an ultrasound wearable that continuously monitors fetal and placental status in high-risk pregnancy patients, transmitting data securely over BLE to a gateway and then to the cloud for clinician review. The device uses a modified ultrasound doppler sensor connected to a low-power microcontroller (XIAO nRF52840), allowing it to run for at least 8 hours while worn like a patch. This enables continuous, non-invasive fetal monitoring that can move patients from hospital-based surveillance toward supervised outpatient and eventually home monitoring.

### Target Market & Demographics

**Who will be using your product?**

* Pregnant patients with high-risk pregnancies and the clinicians caring for them
  * Maternal-fetal medicine physicians, OB/GYNs, nurses, sonographers
* Patient will wear the device, while clinicians could use the monitoring data to evaluate fetal and placental status
* [https://www.google.com/url?q=https://www.nature.com/articles/s41587-026-03140-1&amp;sa=D&amp;source=docs&amp;ust=1790555032314728&amp;usg=AOvVaw0OOjyAJ1VUfG3IGpYCQVqr](https://www.nature.com/articles/s41587-026-03140-1)

**Who will be purchasing the product?**

* B2B
* Hospitals, health systems, maternal-fetal medicine clinics, etc.
* Eventually could be prescribed for home monitoring, with health systems or insurers paying for the device/monitoring services

**Where would it be deployed?**

* Start in the United States, initially in hospitals and high-risk pregnancy/MFM clinics
* Second stage: at-home monitoring for patients who need frequent surveillance but don’t need hospitalization
* Deployment pathway: hospital/MFM clinic -> hospital-supervised outpatient monitoring -> remote/home monitoring

**How large is the market?**

* [https://www.thebusinessresearchcompany.com/report/wearable-ultrasound-patches-market-report](https://www.thebusinessresearchcompany.com/report/wearable-ultrasound-patches-market-report)
* September 2026 market report: estimates global wearable ultrasound patch market at about $800 million and $1.93 billion by 2030
* [https://www.fortunebusinessinsights.com/wearable-ultrasound-devices-market-115681](https://www.fortunebusinessinsights.com/wearable-ultrasound-devices-market-115681)
* Broader: ultrasound wearable devices (not just patches)
  * 2026 global market: $2.31 billion with North America accounting for 38.26% of the market in 2025
* TAM: $0.9–2.3B global wearable-ultrasound market in 2026, depending on market definition
* Initial SAM: U.S. maternal/fetal monitoring applications within hospitals and high-risk pregnancy care

**How much do we expect to capture?**

* Hospitals using system x systems/hospital x hardware price x recurring monitoring/software revenue
* Patch? Reusable reader + disposable patch? Hardware + subscription model?

**What competitors are already in the space?**

* [Sonus Microsystems](https://www.sonusmicrosystems.com/): AI-powered wearable ultrasound patch, initially emphasizing cardiac monitoring

  * [Announced in July 2026](https://www.sonusmicrosystems.com/post/sonus-microsystems-autonomous-ultrasound-ai-platform-selected-for-major-arpa-h-maternal-health-awar): autonomous ultrasound AI **	**platform had been selected for ARPA-H maternal-health project involving placental assessment and fetal hypoxia
  * [September 2026](https://www.sonusmicrosystems.com/post/sonus-microsystems-and-medtronic-partner-to-advance-ai-powered-maternal-health-monitoring): announced a partnership with Medtronic to evaluate its wearable ultrasound technology in pregnant women at risk of early-onset preeclampsia
    * Focused on maternal cardiac and hemodynamic monitoring
  * Novel polymer-MEMS ultrasound transducer technology ([polyCMUTs](https://www.sonusmicrosystems.com/technology))
* There are other fetal monitoring competitors
* [Philips Avalon fetal monitoring](https://www.usa.philips.com/healthcare/brand/fetal-monitors): wireless fetal and maternal monitoring using ECG/EMG
* [GE Healthcare Novii++](https://www.gehealthcare.com/en-us/products/maternal-infant-care/fetal-monitors/novii-wireless-patch-system): wireless adhesive fetal-monitoring system
* Measures fetal heart rate, maternal heart rate, uterine activity
* [UPatch research](https://www.nature.com/articles/s41587-026-03140-1): demonstrated wearable ultrasound measurements in pregnancy and autonomous blood-vessel tracking

**How do we differentiate ourselves from our competitors?**

* Existing fetal monitors: fetal HR, maternal HR, contractions
  * Sonic: Fetal HR + doppler blood-flow info + potential fetal/placental hemodynamic information
* How we differentiate from Sonus
* [Sonus](https://www.sonusmicrosystems.com/): AI-powered wearable echocardiography platform for cardiac monitoring. Patient applies the patch, ultrasound data goes to the cloud, AI extracts cardiac parameters, and information goes to the physician
* Just entered maternal health
* July 2026 ARPA-H: specifically involves placental health and identifying pregnancies at risk of fetal hypoxia
* Fundamental innovation: proprietary polymer MEMS/polyCMUT ultrasound array
* Building customizable flexible ultrasound transducers that can be applied to different clinical problems
* Sonic:
* Fetal-monitoring system
* Product designed around a specific workflow
* High-risk pregnancy -> continuous fetal/placental surveillance -> clinical monitoring -> hospital -> outpatient -> home
* Sonus building the ultrasound platform, Sonic builds the fetal-monitoring solution

### Stakeholders

We reached out to:

1. Robert Prendergast - Clinical Engineer Architect at Penn Medicine

   1. Bob got back to us:
      1. Thanks for reaching out. This sounds like an interesting project, and I’d be happy to spend some time with the team to discuss it and provide some perspective from the Clinical Engineering side.
      2. I also added Mike Soltys to the conversation. Mike may have some additional insights to provide, and I thought this was a project he might be interested in as well.
      3. There are definitely some considerations around medical device connectivity, network architecture, cybersecurity, authentication, data flow, and how a solution like this could potentially fit within a clinical environment. I’d be happy to talk through some of those areas with the team.
      4. Feel free to send over a few dates and times that work for everyone over the next couple of weeks, and we can find something that works.
2. Martine Kersaint - Director of Clinical Engineering at Penn Medicine
3. Steven Koza - Corporate Director at Penn Medicine and manager of Clinical Engineering Department at Penn Medicine

### System-Level Diagrams

![1790555857793](image/README/1790555857793.png)

![1790555870424](image/README/1790555870424.png)

### Security Requirements Specification

### Overview

The device will use the MCU’s built-in security features to verify integrity of OTA software updates, as well as encrypt all BLE data sent to the gateway. The gateway will use authenticated encryption when forwarding data to AWS IoT.

### Definitions, Abbreviations

MITM: Man-In-The-Middle

OTA: Over The Air

### Functionality

SEC 01 – Data shall be protected against interception and tampering over the air. The connection between the wearable and the gateway must use secure pairing to prevent MITM attacks. The device must also encrypt the actual ultrasound data before transmitting it.

SEC 02 – The system shall reject communications from unauthorized or tampered origins. The gateway must use digital certificates to prove its identity before sending data to the AWS cloud. The device must check signatures on OTA software updates and reject any software updates not signed by the developer.

SEC 03 – The wearable shall use the nRF7002DK security hardware to store cryptographic keys.

SEC 04 – The wearable should sign all packets so that the backend can verify their integrity.

### Hardware Requirements Specification

### Overview

The hardware for this project will consist of an ultrasound sensor connected to an MCU capable of digital signal processing and BLE. This hardware will be powered by a rechargeable battery, emulating the functionality constraints of a wearable. The device will have a power LED and connection status LED. The wearable devices will be connected to a BLE gateway with internet connectivity.

### Definitions, Abbreviations

BLE: Bluetooth Low Energy

Wearable: the “feels-like” prototype of the device attached to a patient that includes the ultrasound sensor

SPI: Serial Peripheral Interface

### Functionality

HRS 01 – Wearable shall be based on an MCU with BLE 5.0 support, specifically the nRF7002DK.

HRS 02 – Wearable shall receive ultrasound data via a digital signal from the modified ultrasound doppler using a level shifter as needed.

HRS 03 – Wearable shall be functional for at least 1 week as calculated by the average power draw of the device and capacity of battery.

HRS 04 – Wearable shall have two indicator LEDs, the power LED and connection status LED.

HRS 05 – Wearable shall indicate whether it is powered on by illuminating the power LED.

HRS 06 – Wearable shall support a BLE range of 5m and should support up to 10m with line-of-sight.

### Software Requirements Specification

### Overview

The MCU will read in data from the ultrasound sensor and process this data into a lightweight format that can be forwarded on to the gateway over BLE. The BLE stack will use a custom GATT service to transmit the data at a regular frequency. Data collection and processing should be robust enough that a brief disconnection won’t result in data duplication. Wearables should be monitored in AWS IoT Core so that a web application can display this data to doctors and clinical engineers can perform troubleshooting and push software updates as needed.

### Users

* Patients will be using the actual wearable device while in the hospital
* Doctors will monitor the device using the web app
* Clinical engineers will use AWS IoT Core to troubleshoot issues with devices and push software updates

### Definitions, Abbreviations

BLE: Bluetooth Low Energy

Wearable: the “feels-like” prototype of the device attached to a patient that includes the ultrasound sensor

GATT: Generic Attribute Profile

### Functionality

SRS 01 – Wearable shall transmit fetal heart rate over BLE 5.0 to the gateway when connected with a frequency of at least 1-2Hz

SRS 02 – Wearable shall implement a custom GATT service to transmit device information and health data to the gateway

SRS 03 – Wearable shall indicate whether the device is connected to the gateway by solidly illuminating its status LED, blink the status LED if attempting to connect, or turn off the status LED if it failed to connect

SRS 04 – Wearable shall attempt to reconnect with the gateway as long as the BLE physical link layer continues to function on the device. The wearable should buffer sensor data for up to 1 hour of disconnection and send this data to the gateway immediately once back online.

SRS 05 – The device should support roaming between multiple gateways, ensuring no data loss (or duplication) when moving between gateways

SRS 06 – The gateway shall forward data when it receives it from connected wearables to AWS IoT Core

SRS 07 – A web application will display detailed data sent from each wearable using an AWS backend

## Wireless Demo & Secure Firmware Updates

### Firmware Security Implementation

(3.5.1)
- two-stage FOTA system where nRF7002 DK acts as gateway and XIAO nRF52840 devices are the wearable endpoints
![alt text](image-4.png)

![alt text](image-3.png)

Gateway FOTA: nRF7002 DK downloads its own signed fw image over Wi-Fi, stores it in its secondary slot, and uses MCUboot to install update

Wearable FOTA: gateway downloads signed fw image intended for XIAO devices over Wi-Fi, then distributes it to each XIAO over BLE. Each XIAO stores the image in its own secondary slot and uses its own MCUboot instance to verify and install it

nRF7002 DK memory layout:
![alt text](image-1.png)
- external flash partition: Gateway MCUboot secondary slot (1 MB), XIAO signed fw staging (1 MB), additional image storage / future updates (2 MB), remaining flash (4 MB)

|   | nRF7002 DK (gateway) | XIAO nRF52840 (wearable)
| ------------ | ------------ | ------------ |
| Internal application flash    | 1 MB | 1 MB |
| External flash      | 8 MB onboard | 2 MB onboard |
| Proposed bootloader allocation     | 64 KB  | 48 KB |
| Application code size | 896 KB max (prob less due to nRF5340 network-core fw, settings, and other partitions) | 448 KB max |
| Wireless FOTA | WiFi | BLE |
| Bootloader | MCUboot | MCUboot |

nRF7002 DK:
![alt text](image-2.png)

XIAO:
| Internal flash partition  | Proposed Size |
| ------------ | ------------ |
| MCUboot | 48 KB |
| Primary application | 448 KB |
| Secondary application | 448 KB |
| Reserved/metadata | 80 KB |
| Total | 1024 KB |