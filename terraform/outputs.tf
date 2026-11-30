output "worker_name" {
  value = module.farm.script_name
}

output "worker_url" {
  description = "Put this URL into FERMA_CLOUD on the laptop"
  value       = module.farm.url
}

output "kv_namespace_id" {
  value = module.farm.kv_namespace_id
}
