output "worker_name" {
  value = module.farm.script_name
}

output "worker_url" {
  description = "Put this URL into FERMA_CLOUD on the laptop"
  value       = module.farm.url
}
