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

![1790555857793](readme_images/1790555857793.png)

![1790555870424](readme_images/1790555870424.png)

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

**(3.5.1) Two-stage firmware update architecture**

The system uses an nRF7002 DK (nRF5340 application processor with nRF7002 Wi-Fi) as its gateway and XIAO nRF52840 devices as wearable endpoints. The architecture supports two update paths:

1. The gateway updating its own firmware over Wi-Fi.
2. The gateway relaying a wearable firmware image over BLE.

```mermaid
flowchart TD
    C["nRF Cloud / Memfault release management"]
    G["nRF7002 DK Gateway"]
    S["External SPI Flash: MCUboot secondary slot (896 KiB)"]
    B["MCUboot verifies signed image and installs update"]
    P["Internal primary image: TF-M + Gateway application"]
    K["Confirm test image after cloud reconnection"]
    X["XIAO nRF52840 Wearable"]
    Y["MCUboot verifies and installs; gateway confirms after reconnect"]

    C -->|"HTTPS over Wi-Fi"| G
    G -->|"Gateway FOTA: configured"| S
    S --> B
    B --> P
    P --> K
    G -->|"Wearable FOTA: image streamed over BLE (MCUmgr SMP)"| X
    X --> Y
```

**Gateway FOTA:**

The gateway identifies itself with the application version in `gateway/VERSION`. It connects to Wi-Fi and uses nRF Cloud powered by Memfault for release management.

The firmware enables the Memfault FOTA backend, image manager, and MCUboot. The gateway's uplink thread checks for a new release automatically every hour (`CONFIG_GATEWAY_TICK_INTERVAL_SECS`), unless a wearable update is in progress. In a debug build (below), the check can also be requested with the `mflt get_latest_release` shell command.

**Release and debug builds:**

`gateway/prj.conf` is the release configuration: no shells, warning/error logging only. `gateway/overlay-debug.conf` adds the Wi-Fi, network, Wi-Fi credential and Memfault (`mflt`) shells, full logging and stack-usage reporting. To use it, add it as an extra Kconfig fragment (VS Code: "Extra Kconfig fragments"; command line: `west build ... -- -DEXTRA_CONF_FILE=overlay-debug.conf`) and do a pristine build. Coredumps, metrics and FOTA work the same in both builds; the debug build adds commands like `mflt test assert` to trigger a coredump on demand.

A gateway firmware update is designed to follow these steps:

1. Connect to Wi-Fi and check for a new firmware release.
2. Download the firmware image to the external-flash secondary slot.
3. Verify the signed image using MCUboot and an ECDSA P-256 signing key.
4. Install the updated firmware during reboot.
5. Confirm the test image following a successful Memfault upload after network reconnection.

The image confirmation mechanism provides a rollback safeguard if the updated firmware cannot complete the required confirmation process.

**Wearable FOTA and telemetry relay:**

The gateway connects to up to 4 XIAOs and acts for them toward nRF Cloud, so no phone is needed. Details are in [`gateway/README.md`](gateway/README.md).

- **Telemetry:** each XIAO streams its Memfault data (coredumps, metrics, logs) to the gateway over the Memfault Diagnostic Service. The gateway uploads it to nRF Cloud under the XIAO's own serial, from a single uplink thread that also uploads the gateway's own data.
- **Updates:** every hour, and when a XIAO connects, the gateway reads the XIAO's version over MCUmgr SMP and asks nRF Cloud for a release for it (hardware version `xiao_ble`, software type `wearable`). The signed image streams from nRF Cloud through the gateway into the XIAO's secondary slot. MCUboot on the XIAO verifies and installs it, and the gateway confirms the new image once the XIAO reconnects with the new version; if MCUboot reverted it, the gateway waits 24 hours before retrying. XIAOs are updated one at a time; others wait in a queue.
- **Time:** the gateway sets its clock over SNTP and serves it to the XIAOs over the Bluetooth Current Time Service, so their Memfault events carry real timestamps.

#### Memory and Firmware Comparison

| Property | nRF7002 DK Gateway | XIAO nRF52840 Wearable |
|---|---|---|
| Internal application-core flash | 1 MiB | 1 MiB |
| External flash | 8 MiB MX25R64 | 2 MiB onboard |
| MCUboot | Configured, 64 KiB boot partition | Configured |
| Primary firmware image | 896 KiB combined TF-M + nonsecure application slot | 448 KiB |
| Nonsecure application partition | 768 KiB | Not defined |
| Secondary firmware image | 896 KiB external flash | 448 KiB |
| Wireless FOTA | Wi-Fi / HTTPS | BLE (MCUmgr SMP), relayed by the gateway |
| Firmware signing | ECDSA P-256 | ECDSA P-256 (same team key) |
| Implementation status | Gateway FOTA configured | Wearable FOTA through the gateway implemented |

#### nRF7002 DK Internal Flash Layout

The nRF5340 application core contains 1 MiB of internal flash.

The committed firmware configuration allocates this flash between MCUboot, the TF-M secure firmware, the nonsecure gateway application, TF-M secure storage, and nonsecure storage (which holds the Memfault coredump).

```mermaid
flowchart TB
    A["0x00000 - 0x0FFFF<br/>MCUboot<br/>64 KiB"]
    B["0x10000 - 0x2FFFF<br/>TF-M Secure Image<br/>128 KiB"]
    C["0x30000 - 0xEFFFF<br/>Nonsecure Gateway Application<br/>768 KiB"]
    D["0xF0000 - 0xF7FFF<br/>TF-M Secure Storage<br/>32 KiB"]
    E["0xF8000 - 0xFBFFF<br/>Nonsecure Storage (free)<br/>16 KiB"]
    F["0xFC000 - 0xFFFFF<br/>Memfault Coredump<br/>16 KiB"]

    A --> B
    B --> C
    C --> D
    D --> E
    E --> F
```

| Internal flash partition | Address range | Size |
|---|---|---:|
| MCUboot | `0x00000 - 0x0FFFF` | 64 KiB |
| TF-M secure image | `0x10000 - 0x2FFFF` | 128 KiB |
| Nonsecure gateway application | `0x30000 - 0xEFFFF` | 768 KiB |
| TF-M secure storage (PS, ITS, OTP) | `0xF0000 - 0xF7FFF` | 32 KiB |
| Nonsecure storage (free; for settings later) | `0xF8000 - 0xFBFFF` | 16 KiB |
| Memfault coredump storage | `0xFC000 - 0xFFFFF` | 16 KiB |
| **Total** | | **1,024 KiB** |

The combined primary firmware image slot occupies 896 KiB, consisting of the 128 KiB secure image region and the 768 KiB nonsecure application partition.

The actual usable application binary size is smaller because of image headers, trailers, and other build constraints.

Coredumps are saved to internal flash (`CONFIG_MEMFAULT_NCS_INTERNAL_FLASH_BACKED_COREDUMP`), as on the XIAO, so they survive a power loss until they are uploaded. The coredump partition sits inside the 32 KiB nonsecure `storage` partition, because TF-M marks only the application and that partition as nonsecure. A separate partition placed after it would stay secure, and the coredump write would fault.

The nRF5340 network core has its own separate flash memory (256 KiB). Therefore, the Bluetooth controller firmware (`ipc_radio`, ~145 KiB) does not consume the application core's 1 MiB flash allocation, and shrinking it would not free any application flash.

#### nRF7002 DK External Flash Layout

The nRF7002 DK includes an 8 MiB MX25R64 external SPI flash device.

The current firmware defines an 896 KiB MCUboot secondary image slot and a 128 KiB partition holding the nRF7002 Wi-Fi firmware patch. Keeping the patch here instead of in the application saves ~86 KiB of internal flash.

```mermaid
flowchart TB
    A["0x000000 - 0x0DFFFF<br/>MCUboot Secondary Image Slot<br/>896 KiB"]
    W["0x0E0000 - 0x0FFFFF<br/>nRF7002 Wi-Fi Firmware Patch<br/>128 KiB"]
    B["0x100000 - 0x7FFFFF<br/>Unallocated External Flash<br/>7,168 KiB"]

    A --> W
    W --> B
```

| External flash partition     | Address range           |                Size |
| ---------------------------- | ----------------------- | ------------------: |
| MCUboot secondary image      | `0x000000 - 0x0DFFFF` |             896 KiB |
| nRF7002 Wi-Fi firmware patch | `0x0E0000 - 0x0FFFFF` |             128 KiB |
| Unallocated external flash   | `0x100000 - 0x7FFFFF` |           7,168 KiB |
| **Total**              |                         | **8,192 KiB** |

The secondary slot is defined in:

- `gateway/boards/nrf7002dk_nrf5340_cpuapp_ns.overlay`
- `gateway/sysbuild/mcuboot.overlay`

The Wi-Fi patch partition is defined in `gateway/boards/nrf7002dk_nrf5340_cpuapp_ns.overlay`. `west flash` writes the patch together with the other images (the `nrf70_patch` domain). Over-the-air updates replace only the application, so the patch stays the same until the board is reflashed over USB. This is fine as long as the gateway stays on the same nRF Connect SDK version, because the patch has to match the Wi-Fi driver in the application. After an SDK upgrade, reflash the board over USB. If the patch is missing or corrupted, the Wi-Fi driver fails its SHA-256 check at boot and Wi-Fi does not start.

A dedicated wearable-image staging partition may be added in a future firmware revision.

#### XIAO nRF52840 Memory Layout

The XIAO nRF52840 contains 1 MiB of internal flash and 2 MiB of onboard external flash.

The factory Adafruit UF2 bootloader is kept, and MCUboot is chained after it: the UF2 bootloader always starts the image at `0x27000`, so MCUboot lives there and starts the application from its primary slot. Double-tapping reset still enters the UF2 bootloader, so a board can always be recovered by copying a UF2 file to it. The update slot is on the 2 MiB QSPI flash, which leaves 740 KiB for the application.

| Internal flash partition                               | Address range         |                Size |
| ------------------------------------------------------ | --------------------- | ------------------: |
| MBR + SoftDevice area (reserved by the UF2 bootloader) | `0x00000 - 0x26FFF` |             156 KiB |
| MCUboot                                                | `0x27000 - 0x32FFF` |              48 KiB |
| Primary application slot                               | `0x33000 - 0xEBFFF` |             740 KiB |
| Settings storage (Bluetooth bonds)                     | `0xEC000 - 0xEFFFF` |              16 KiB |
| Memfault coredump storage                              | `0xF0000 - 0xF3FFF` |              16 KiB |
| Adafruit UF2 bootloader                                | `0xF4000 - 0xFFFFF` |              48 KiB |
| **Total**                                        |                       | **1,024 KiB** |

| External QSPI flash partition | Address range           |                Size |
| ----------------------------- | ----------------------- | ------------------: |
| MCUboot secondary slot        | `0x000000 - 0x0B8FFF` |             740 KiB |
| Unallocated                   | `0x0B9000 - 0x1FFFFF` |           1,308 KiB |
| **Total**               |                         | **2,048 KiB** |

```mermaid
flowchart TB
    S["MBR + SoftDevice area<br/>156 KiB (reserved)"]
    A["MCUboot<br/>48 KiB"]
    B["Primary Application<br/>740 KiB"]
    D["Settings<br/>16 KiB"]
    C["Memfault coredump<br/>16 KiB"]
    U["UF2 bootloader<br/>48 KiB"]
    X["QSPI: Secondary Application<br/>740 KiB"]

    S --> A
    A --> B
    B --> D
    D --> C
    C --> U
    X -.->|"MCUboot swap"| B
```

The layout is defined in `peripheral_hr/boards/xiao_ble_mcuboot_partitions.dtsi`.

Coredumps are saved to the internal flash partition (`CONFIG_MEMFAULT_NCS_INTERNAL_FLASH_BACKED_COREDUMP`) instead of Memfault's default RAM region, because the RAM copy did not survive the reset (most likely overwritten by the UF2 bootloader, which runs before MCUboot on every reset). In flash, a coredump also survives a power loss until it is uploaded. The space comes from the settings partition, which was 32 KiB by default and only holds a few Bluetooth bonds.

**Flashing the XIAO:** a build produces `build/merged.uf2` (MCUboot plus the signed application). Double-tap reset to mount the XIAO's UF2 drive and copy `merged.uf2` onto it. The application's own `zephyr.uf2` is no longer generated, because without MCUboot it would not boot.

**Wearable OTA and diagnostics:** the XIAO runs the Memfault SDK (coredumps, metrics including `heart_rate_bpm` and `battery_soc_pct`), the Memfault Diagnostic Service (MDS) and an MCUmgr SMP server for OTA updates, following the NCS `peripheral_mds` and `peripheral_lbs` OTA samples. The gateway uploads its diagnostics and installs releases (hardware version `xiao_ble`, software type `wearable`, version from `peripheral_hr/VERSION`); nRF Connect Device Manager on a phone can do the same when the gateway isn't connected to it. `peripheral_hr/overlay-debug.conf` adds a shell on the USB serial port with `mflt` commands such as `mflt test assert`.

#### Firmware Update Security

The intended firmware-update architecture incorporates several security mechanisms:

1. **Signed firmware images:** MCUboot verifies firmware authenticity before installation.
2. **Secure bootloader:** MCUboot controls installation of updated firmware images.
3. **Secondary image storage:** New firmware is staged separately from the currently running application.
4. **Firmware confirmation and rollback:** The gateway confirms its own test image after successfully reconnecting and uploading to Memfault, and confirms a XIAO's test image once the XIAO reconnects running the new version.
5. **Version management:** Gateway firmware releases are identified using application version information.

The gateway and the XIAO both implement signed images, MCUboot and staged updates, signed with the same team key. On the XIAO, the test image is confirmed over SMP by the updating client (the gateway, or nRF Connect Device Manager), and MCUboot reverts it otherwise.

#### Concept Refinement

(3.8.1) Update your concept as needed in the following sections (if no changes, paste your prior work):

* Description
  We are creating an ultrasound wearable gateway that can be integrated into existing clinical technology ecosystems.
* Product Function
  We are creating an ultrasound wearable that continuously monitors fetal and placental status in high-risk pregnancy patients, transmitting data securely over BLE to a gateway and then to the cloud for clinician review. The device uses a modified ultrasound doppler sensor connected to a low-power microcontroller (XIAO nRF52840), allowing it to run for at least 8 hours while worn like a patch. This enables continuous, non-invasive fetal monitoring that can increase ultrasound accessibility for patients while in the hospital.
* Target Market & Demographics

- Patients and clinical users. Patients with high-risk pregnancies would wear the device. MFM physicians, OB/GYNs, nurses and sonographers would review the measurements or support placement and monitoring.
- Buyer and rollout. Hospitals, health systems and MFM clinics are the initial B2B buyers. The proposed rollout starts with hospital-supervised deployment and expands to supervised outpatient and eventually home monitoring as evidence and workflow readiness allow. The launch model assumes direct institutional sales and no reimbursement revenue.
- Market scope. The two market reports used in the prior concept estimate the 2026 global market at $0.88 billion for wearable ultrasound patches and $2.31 billion for the broader wearable ultrasound devices category. These are different market definitions and give context for the overall opportunity. The initial serviceable segment is U.S. hospital and MFM programs that manage high-risk pregnancies. The launch model illustrates 25 buying accounts at 10 starter kits per account, or 250 kits. This is a bottom-up planning case. It does not represent customer commitments or a measured market share. [Wearable ultrasound patches market](https://www.thebusinessresearchcompany.com/report/wearable-ultrasound-patches-market-report) , [Wearable ultrasound devices market](https://www.fortunebusinessinsights.com/wearable-ultrasound-devices-market-115681)
- Alternatives and differentiation. Philips Avalon and GE HealthCare Novii are established fetal-monitoring alternatives. Sonus Microsystems is an adjacent wearable-ultrasound developer. Sonic’s proposed differentiation is a Doppler workflow designed around high-risk fetal and placental surveillance, with a reusable reader and a replaceable patient-contact patch. Blood-flow and placental measurements remain objectives to validate. [Philips Avalon](https://www.usa.philips.com/healthcare/brand/fetal-monitors) , [GE HealthCare Novii](https://www.gehealthcare.com/en-us/products/maternal-infant-care/fetal-monitors/novii-wireless-patch-system) , [Sonus technology](https://www.sonusmicrosystems.com/technology)

#### Stakeholders

We have had conversations with two stakeholders and will be hosting another conversation on Friday, November 20th. We have talked with Bob Prendergast and Mike Soltys, Clinical Architects at Penn Medicine, and Dr. Martine Kersaint, the Director of Clinical Engineering at Penn Medicine. On Friday, we will be talking with Ron Espiritu, Medical Device Integrator at Penn Medicine.

Notes:

* Chat with Bob and Mike: https://docs.google.com/document/d/1jrlD8wuljNGiK4VEGROPe_4BRF1mB8VdrvkL0kVX3sU/edit?usp=sharing
* Chat with Dr. Kersaint: https://docs.google.com/document/d/13gDqgw3P-ktieFPadEYiuZpKRXl7GY7x6e0ig-Hkj9k/edit?usp=sharing

System-level Diagrams

![1794852490047](readme_images/1794852490047.png)

```mermaid
flowchart LR
    P["Replaceable adhesive and acoustic pad"] --- W["Reusable Doppler wearable<br/>Transducer, analog front end, XIAO and LiPo"]
    T["BME280 ambient temperature sensor<br/>Integrated into wearable"] -->|"I²C temperature readings"| W
    W -->|"BLE Doppler measurements and temperature readings"| G["Powered nRF7002 DK gateway"]
    G -->|"Hospital Wi-Fi and authenticated TLS"| A["Planned AWS IoT Core and data services"]
    A --> C["Clinician dashboard"]
    G -->|"Device diagnostics"| M["nRF Cloud / Memfault"]
    M -->|"Signed firmware release"| G
```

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

### Power Budget

(3.8.2) Create a rough power budget for your end device.
https://docs.google.com/spreadsheets/d/13fedbf2ffC4893KCvCf_ftOv6oxHLuI6/edit?usp=sharing&ouid=111697903646048094775&rtpof=true&sd=true

### Hardware BOM

(3.8.3) Create a detailed Bill of Materials for the physical elements of your product.

Cost per unit for 1k is $90.

https://docs.google.com/spreadsheets/d/13fedbf2ffC4893KCvCf_ftOv6oxHLuI6/edit?usp=sharing&ouid=111697903646048094775&rtpof=true&sd=true

### Software BOM

(3.8.4) Estimate the **software costs of operation** in your product.

Slightly less than $50k per year.

https://docs.google.com/spreadsheets/d/13fedbf2ffC4893KCvCf_ftOv6oxHLuI6/edit?usp=sharing&ouid=111697903646048094775&rtpof=true&sd=true

### Financial Model

(3.8.5) Complete your product’s financial model, including a pricing strategy and sale price.

The proposed pricing strategy is direct institutional sales. The upfront hardware price funds the reusable equipment, installation-facing fulfillment and support. The monthly fee funds the hosted monitoring service and device operations. Separate consumable pricing lets hospitals reorder according to patient use.

| Offer                                                                |                       Proposed sale price |
| -------------------------------------------------------------------- | ----------------------------------------: |
| Starter kit with two reusable wearables, one gateway and one 10-pack |                  **$1,995 per kit** |
| Hosted monitoring subscription                                       | **$149 per deployed kit per month** |
| Replacement adhesive and couplant pack                               |                 **$60 per 10-pack** |

The illustrative launch year assumes **250 starter kits**, **80% subscription attachment**, **six average active months**, and **two 10-packs per active kit per month**, after crediting the starter pack against replacement demand. The workbook projects **$838,560 in revenue** and a **$31,616 modeled operating result** after recurring software costs and the budgeted program costs. The modeled operating margin is **3.8%** and break-even is **235 kits** at the same mix, prices and unit costs. Prices require customer validation. The result excludes taxes, full clinical studies, regulatory clearance and working-capital cash flow.

https://docs.google.com/spreadsheets/d/13fedbf2ffC4893KCvCf_ftOv6oxHLuI6/edit?usp=sharing&ouid=111697903646048094775&rtpof=true&sd=true
