"""Settings, from environment variables (SONIC_*) or a .env file.

Paths are relative to the directory the engine runs in (integration_engine/)
unless absolute. Certificates default to the dev PKI in ../pki/out
(pki/make-certs.sh).
"""

from pathlib import Path

from pydantic_settings import BaseSettings, SettingsConfigDict

# integration_engine/src/sonic_engine/config.py -> repository root
REPO_ROOT = Path(__file__).resolve().parents[3]
PKI = REPO_ROOT / "pki" / "out"


class Settings(BaseSettings):
    model_config = SettingsConfigDict(env_prefix="SONIC_", env_file=".env", extra="ignore")

    db_path: Path = Path("engine.db")
    contract_schema: Path = REPO_ROOT / "contract" / "ingest-batch.schema.json"
    max_body_bytes: int = 16 * 1024

    # Gateway API: HTTPS with mutual TLS. Gateways must present a client
    # certificate from the gateway CA whose CN is their serial.
    tls_cert: Path = PKI / "engine.crt"
    tls_key: Path = PKI / "engine.key"
    tls_client_ca: Path = PKI / "gateway-ca.crt"

    # Wearable signatures (SEC 04, signing.py): readings of signed types are
    # dropped unless signed by the XIAO, whose certificate (issued by
    # wearable_ca) a gateway forwarded, or is in wearable_certs_dir
    # (<serial>.crt, optional pre-loading).
    require_signatures: bool = True
    wearable_ca: Path = PKI / "wearable-ca.crt"
    wearable_certs_dir: Path = PKI / "wearables"
    # Signed readings from a XIAO whose certificate hasn't arrived yet (the
    # gateway forwards it after each handshake) are kept this long
    hold_unverified_s: int = 3600

    # "openemr" or "log"
    hospital: str = "log"
    # One reading per window of this many seconds is sent; 0 sends every sample
    reading_interval_s: int = 60
    # How long after a window ends to wait for late samples before sending its
    # summary. Must cover the gateway's batch period (10 s) and a retry or two.
    window_grace_s: int = 30
    forward_period_s: float = 2.0
    # Live trace: series values forwarded as they arrive, unaveraged (FHIR
    # SampledData), in chunks of up to this many values
    trace: bool = True
    trace_max_points: int = 60
    # How often wearable-to-patient associations are synced from the hospital
    # (OpenEMR: the patient's Fetal Heart Rate card). 0: use the CLI's
    # "assign" instead.
    assignment_sync_s: float = 15.0

    # OpenEMR, as a SMART Backend Services client (client_credentials grant,
    # private_key_jwt). The engine signs token requests with openemr_key;
    # OpenEMR holds only the public key.
    openemr_base_url: str = "https://localhost:9300"
    openemr_site: str = "default"
    openemr_client_id: str = ""
    openemr_key: Path = Path("openemr-client.key")
    # CA that OpenEMR's HTTPS certificate must chain to (never skipped)
    openemr_ca_cert: Path = PKI / "server-ca.crt"
    # Encounter.class code for the monitoring encounter OpenEMR files vitals under
    openemr_encounter_class: str = "AMB"
