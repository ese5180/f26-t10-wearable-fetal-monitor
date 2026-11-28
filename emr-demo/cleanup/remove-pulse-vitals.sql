-- One-off cleanup (2026-11-27): removes the vitals forms the integration
-- engine wrote before oe-module-sonic existed, when fetal heart rate was
-- filed as the patient's pulse. The engine re-sends those readings, which
-- the module stores correctly as "Fetal Heart rate".
--
-- Only vitals written by the engine's system user (oe-system) that hold a
-- pulse and nothing else (no blood pressure, temperature, weight, height,
-- respiration, oxygen saturation). Removes per form: the forms row, the
-- form_vitals row, its uuid_registry row, its uuid_mapping rows (OpenEMR's
-- FHIR Observation ids for it) and their uuid_registry rows.
--
-- Run from emr-demo/:
--   docker compose exec -T mysql mariadb -uroot -proot openemr < cleanup/remove-pulse-vitals.sql
start transaction;

create temporary table pulse_only as
  select v.id, v.uuid from form_vitals v
  join forms f on f.form_id = v.id and f.formdir = 'vitals'
  where v.user = 'oe-system'
    and coalesce(v.pulse, 0) <> 0
    and coalesce(nullif(v.bps, ''), 0) = 0 and coalesce(nullif(v.bpd, ''), 0) = 0
    and coalesce(v.temperature, 0) = 0 and coalesce(v.weight, 0) = 0
    and coalesce(v.height, 0) = 0 and coalesce(v.respiration, 0) = 0
    and coalesce(v.oxygen_saturation, 0) = 0;
select count(*) as vitals_to_remove from pulse_only;

create temporary table pulse_mappings as
  select m.uuid from uuid_mapping m join pulse_only p on m.target_uuid = p.uuid;

delete r from uuid_registry r join pulse_mappings m on r.uuid = m.uuid where r.table_name = 'uuid_mapping';
select row_count() as mapping_registry_removed;
delete m from uuid_mapping m join pulse_only p on m.target_uuid = p.uuid;
select row_count() as uuid_mapping_removed;
delete r from uuid_registry r join pulse_only p on r.uuid = p.uuid where r.table_name = 'form_vitals';
select row_count() as vitals_registry_removed;
delete f from forms f join pulse_only p on f.form_id = p.id and f.formdir = 'vitals';
select row_count() as forms_removed;
delete v from form_vitals v join pulse_only p on v.id = p.id;
select row_count() as form_vitals_removed;

commit;
