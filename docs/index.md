---
layout: default
title: SonoNest - ESE5180 Sonic Squad (Team 10)
---

<nav class="toc" markdown="1">

<p class="toc-title">Contents</p>

* TOC
{:toc}

<p class="toc-link"><a href="milestones.html">Previous milestones →</a></p>

<p class="toc-link"><a href="validation.html">Requirement validation →</a></p>

</nav>

<div class="report" markdown="1">

# SonoNest - ESE5180 Sonic Squad (Group 10)

<p class="repo-link"><a href="https://github.com/ese5180/f26-t10-wearable-fetal-monitor" target="_blank" rel="noopener"><svg aria-hidden="true" width="16" height="16" viewBox="0 0 16 16" fill="currentColor"><path d="M6.766 11.328c-2.063-.25-3.516-1.734-3.516-3.656 0-.781.281-1.625.75-2.188-.203-.515-.172-1.609.063-2.062.625-.078 1.468.25 1.968.703.594-.187 1.219-.281 1.985-.281.765 0 1.39.094 1.953.265.484-.437 1.344-.765 1.969-.687.218.422.25 1.515.046 2.047.5.593.766 1.39.766 2.203 0 1.922-1.453 3.375-3.547 3.64.531.344.89 1.094.89 1.954v1.625c0 .468.391.734.86.547C13.781 14.359 16 11.53 16 8.03 16 3.61 12.406 0 7.984 0 3.563 0 0 3.61 0 8.031a7.88 7.88 0 0 0 5.172 7.422c.422.156.828-.125.828-.547v-1.25c-.219.094-.5.156-.75.156-1.031 0-1.64-.562-2.078-1.609-.172-.422-.36-.672-.719-.719-.187-.015-.25-.093-.25-.187 0-.188.313-.328.625-.328.453 0 .844.281 1.25.86.313.452.64.655 1.031.655s.641-.14 1-.5c.266-.265.47-.5.657-.656"/></svg>View the source code on GitHub</a></p>

## Overview

* **Description.** We are creating an ultrasound wearable and gateway that can be integrated into existing clinical technology ecosystems.
* **Product Function.** We are creating an ultrasound wearable that continuously monitors fetal and placental status in high-risk pregnancy patients, transmitting data securely over BLE to a gateway and then to the cloud for clinician review. The device uses a modified ultrasound doppler sensor connected to a low-power microcontroller (XIAO nRF52840), allowing it to run for at least 8 hours while worn like a patch. This enables continuous, non-invasive fetal monitoring that can increase ultrasound accessibility for patients while in the hospital.
* **Target Market & Demographics**
    - **Patients and clinical users.** Patients with high-risk pregnancies would wear the device. MFM physicians, OB/GYNs, nurses and sonographers would review the measurements or support placement and monitoring.
    - **Buyer and rollout.** Hospitals, health systems and MFM clinics are the initial B2B buyers. The proposed rollout starts with hospital-supervised deployment and expands to supervised outpatient and eventually home monitoring as evidence and workflow readiness allow. The launch model assumes direct institutional sales and no reimbursement revenue.
    - **Market scope.** The two market reports used in the prior concept estimate the 2026 global market at $0.88 billion for wearable ultrasound patches and $2.31 billion for the broader wearable ultrasound devices category. These are different market definitions and give context for the overall opportunity. The initial serviceable segment is U.S. hospital and MFM programs that manage high-risk pregnancies. The launch model illustrates 25 buying accounts at 10 starter kits per account, or 250 kits. This is a bottom-up planning case. It does not represent customer commitments or a measured market share. Sources: [Wearable ultrasound patches market](https://www.thebusinessresearchcompany.com/report/wearable-ultrasound-patches-market-report) , [Wearable ultrasound devices market](https://www.fortunebusinessinsights.com/wearable-ultrasound-devices-market-115681)
    - Alternatives and differentiation. Philips Avalon and GE HealthCare Novii are established fetal-monitoring alternatives. Sonus Microsystems is an adjacent wearable-ultrasound developer. Sonic’s proposed differentiation is a Doppler workflow designed around high-risk fetal and placental surveillance, with a reusable reader and a replaceable patient-contact patch. Blood-flow and placental measurements remain objectives to validate. [Philips Avalon](https://www.usa.philips.com/healthcare/brand/fetal-monitors) , [GE HealthCare Novii](https://www.gehealthcare.com/en-us/products/maternal-infant-care/fetal-monitors/novii-wireless-patch-system) , [Sonus technology](https://www.sonusmicrosystems.com/technology)

## Team

* Harita Trivedi ([GitHub](https://github.com/haritant))
* Cameron Shaw ([GitHub](https://github.com/Camshaft54))
* Praise Ndlovu ([Github)(https://github.com/pbn107))
* Anjali Jathavedam ([GitHub](https://github.com/apjath))

## Stakeholders

We have spoken with a number of stakeholders including Bob Prendergast and Mike Soltys, Clinical Architects at Penn Medicine, Dr. Martine Kersaint, Director of Clinical Engineering at Penn Medicine, and Ron Espiritu, Medical Device Integrator at Penn Medicine. These discussions gave us insights into how to better integrate with Penn Medicine infrastructure while ensuring security and compliance.

## System-level Diagrams

![1794852490047](readme_images/System hardware diagram.png)

## Security Requirements Specification

#### Overview

The device will use the MCU’s built-in security features to verify integrity of OTA software updates, as well as encrypt all BLE data sent to the gateway. The gateway will transmit diagnostics securely to nRFCloud.

#### Functionality

| ID | Requirement |
| -- | ----------- |
| SEC 01 | Data shall be protected against interception and tampering over the air. The connection between the wearable and the gateway must use secure pairing to prevent MITM attacks. The device must also encrypt the actual ultrasound data before transmitting it. |
| SEC 02 | The system shall reject communications from unauthorized or tampered origins. The gateway must use digital certificates to prove its identity before sending data to the EHR. The device must check signatures on OTA software updates and reject any software updates not signed by the developer. |
| SEC 03 | The wearable shall use the nRF7002DK security hardware to store cryptographic keys. |
| SEC 04 | The wearable should sign all packets so that the backend can verify their integrity. |

## Hardware Requirements Specification

#### Overview

The hardware for this project will consist of an ultrasound sensor connected to an MCU capable of digital signal processing and BLE. This hardware will be powered by a rechargeable battery, emulating the functionality constraints of a wearable. The device will have a power LED and connection status LED. The wearable devices will be connected to a BLE gateway with internet connectivity.

#### Functionality

| ID | Requirement | Status |
| -- | ----------- | ------ |
| HRS 01 | Wearable shall use a XIAO nRF52840 Sense to connect to a gateway device over BLE 5.0. | Completed |
| HRS 02 | Wearable shall receive heart rate data over SPI from a modified ultrasound doppler. | [Validated](validation.html#hrs-02) |
| HRS 03 | Wearable shall be functional for at least 1 week as calculated by the average power draw of the device and capacity of battery. | [Validated](validation.html#hrs-03) |
| HRS 04 | Wearable shall indicate connection status (and power status by extension) using an LED. | Completed |
| HRS 05 | Wearable shall support a BLE range of 5m and should support up to 10m with line-of-sight. | [Validated](validation.html#hrs-05) |
| HRS 06 | Gateways shall be nRF7002DK boards that transmit health data over Wi-Fi. | Completed |

## Software Requirements Specification

#### Overview

The MCU will read in data from the ultrasound sensor and process this data into a lightweight format that can be forwarded on to the gateway over BLE. The BLE stack will use a custom GATT service to transmit the data at a regular frequency. Data collection and processing should be robust enough that a brief disconnection won’t result in data duplication. Wearables should be monitored in nRFCloud so that a web application can display this data to doctors and clinical engineers can perform troubleshooting and push software updates as needed.

#### Users

* Patients will be using the actual wearable device while in the hospital
* Doctors will monitor the device using the electronics health record
* Clinical engineers will use nRF Cloud to troubleshoot issues with devices and push software updates

#### Functionality

| ID | Requirement | Status |
| -- | ----------- | ------ |
| SRS 01 | Wearable shall read fetal heart rate at a frequency of at least 1 Hz and send this data over BLE to the gateway at least every 10 seconds. | Completed |
| SRS 02 | Wearable shall implement a custom GATT service to transmit device information and signed heart rate data to the gateway. | Completed |
| SRS 03 | Wearable shall indicate whether device is connected to gateway through a solid status LED or blink the status LED if attempting to connect. | [Validated](validation.html#srs-03) |
| SRS 04 | Wearable shall attempt to reconnect with a gateway as long as the BLE physical link layer continues to function on the device. The wearable should buffer sensor data for up to 3 hours and send this data to the gateway once back online. | [Validated](validation.html#srs-04) |
| SRS 05 | The device should support roaming between multiple gateways, ensuring no data loss when moving between gateways. | [Validated](validation.html#srs-05) |
| SRS 06 | The gateway shall forward data when it receives it from connected wearables to the integration engine. | Completed |
| SRS 07 | An EHR on a remote host shall display live data sent from integration engine using the HL7 FHIR protocol. | Completed |
| SRS 08 | Fetal heart rate data shall be sent to EHR with LOINC 55283-6 and /min units. | Completed |

## Power Budget

The wearable is estimated to draw about **95 mW**, or **31 mA** from the battery. About 87% of that goes to continuous Doppler sensing: the transducer drive and the analog front end. The MCU, BLE radio and status LED make up the rest. On a 500 mAh, 3.7 V LiPo, allowing 80% usable capacity and 85% conversion efficiency, that gives an estimated runtime of **about 13 hours**. This meets the 8-hour session target with about 5 hours of margin.

Actual power consumption data for the MCU/BLE radio was less than **3 mA** on average and **10 mA** at peak.

## Hardware BOM

The estimated hardware cost is **$90 per wearable** at a volume of 1,000 units. The estimated hardware cost of the gateway and packaging at the same volume is $85. The itemized bill of materials is in the [project workbook](https://docs.google.com/spreadsheets/d/13fedbf2ffC4893KCvCf_ftOv6oxHLuI6/edit?usp=sharing&ouid=111697903646048094775&rtpof=true&sd=true).

## Software BOM

Software operating costs are estimated at just under **$10,000 per year**. The itemized costs are in the [project workbook](https://docs.google.com/spreadsheets/d/13fedbf2ffC4893KCvCf_ftOv6oxHLuI6/edit?usp=sharing&ouid=111697903646048094775&rtpof=true&sd=true).

## Financial Model

The proposed pricing strategy is direct institutional sales. The upfront hardware price funds the reusable equipment, installation-facing fulfillment and support. The monthly fee funds the hosted monitoring service and device operations. Separate consumable pricing lets hospitals reorder according to patient use.

| Offer                                                                |                       Proposed sale price |
| -------------------------------------------------------------------- | ----------------------------------------: |
| Starter kit with two reusable wearables, one gateway and one 10-pack |                  **$1,995 per kit** |
| Hosted monitoring subscription                                       | **$225 per gateway per month** |
| Replacement adhesive and couplant pack                               |                 **$50 per 10-pack** |

The illustrative launch year assumes **250 starter kits**, **80% subscription attachment**, **six average active months**, and **two 10-packs per active kit per month**, after crediting the starter pack against replacement demand. The workbook projects **$673,750 in revenue** and a **$30,010 modeled operating result** after recurring software costs and the budgeted program costs. The modeled operating margin is **4.5%** and break-even is **235 kits** at the same mix, prices and unit costs. Prices require customer validation. The result excludes taxes, full clinical studies, regulatory clearance and working-capital cash flow. The full model is in the [project workbook](https://docs.google.com/spreadsheets/d/13fedbf2ffC4893KCvCf_ftOv6oxHLuI6/edit?usp=sharing&ouid=111697903646048094775&rtpof=true&sd=true).

## Retrospective

### What Went Well

<!-- 3.13.2: What parts of the project would you consider a success? Why? -->

The project was successful in many ways. An initial concern was that we would not be able to draw the real data from our doppler due to obscure parts on their PCB. We used the logic analyzer on various parts of the board to no avail, until realizing the sampling rate was not high enough. In the end, we were able to tap into their SPI interface to get the real heart rate data through the doppler and to our EHR.

We also had success on the firmware end. We were able to implement many features, such as gateway hopping, data storage for 3 hours in case of disconnection, and hosting up to 4 wearables on one gateway. All of this was done securely with the setting of a hospital, patients, and medical data privacy in mind. 

### What Didn't Go Well

<!-- 3.13.3: What parts of the project didn't go well? Why? -->

While we were able to extract data from the doppler, it ended up being very noisy and jumping between extreme values. We chose not to smooth or filter this data as to not tamper with what would be true medical data. 

### What We Would Do Differently

<!-- 3.13.4: Given finite time and money, how would you change your development approach? -->

We would invest in higher quality doppler sensors that can also match the form factor of the rest of the patch. We would also invest in a custom board to ensure reliability of the patches and clean up the hardware. We could additionally determine if there are other sensors that would make sense to incorporate into the patch design.

### Design Changes

<!-- 3.13.5: Would you change the system design? E.g. wireless protocol choice, other sensors/actuators, what the target market wanted -->

Through our stakeholder interviews, we heard a preference for WiFi over BLE as the wireless protocol due to increased compatibility with their current technology system. We chose to go with BLE due to availability and small form factor of the XIAO board. In a future iteration of this product, we would source a board with WiFi capability in hospitals. BLE may still be useful for this kind of device in the home, but we would spend more time on increasing the range of the connection, such as by using Coded PHY.

## AI Disclosure

<!-- 3.13.9: How did you leverage AI throughout this project? -->

We used AI (Claude, ChatGPT) throughout firmware development and testing. We used AI-generated code alongside our own code in our firmware. AI also assisted with the financial modeling. 

## Acknowledgements

<!-- Also cite external libraries here: the manual requires them to be cited on the final website -->

We extend enormous gratitude to Bill at Siemens Healthineers for his guidance throughout the project in component selection, data collection, and demonstration.

We thank our Professor Nick for his mentorship and pushing us to explore this idea. 

We thank our TAs Krishna and Abhilash for a multitude of ideas to bolster this project.

</div>

<script src="{{ '/assets/js/toc.js' | relative_url }}" defer></script>

<!-- Hover definitions -->
*[BLE]: Bluetooth Low Energy
*[EHR]: Electronic Health Record
*[GATT]: Generic Attribute Profile
*[HL7 FHIR]: Health Level 7 Fast Healthcare Interoperability Resources
*[LOINC]: Logical Observation Identifiers Names and Codes
*[MITM]: Man-In-The-Middle
*[OTA]: Over The Air
*[SPI]: Serial Peripheral Interface
*[Wearable]: The prototype device attached to a patient that includes the ultrasound sensor
*[Gateway]: The prototype wall-powered device near where the wearable is used
*[Gateways]: The prototype wall-powered devices near where the wearable is used
*[integration engine]: Middleware for aggregating and translating SonoNest JSON data into a format accepted by an EHR
*[Integration engine]: Middleware for aggregating and translating SonoNest JSON data into a format accepted by an EHR
