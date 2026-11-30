output "script_name" {
  description = "Deployed Worker name"
  value       = cloudflare_workers_script.farm.script_name
}

output "url" {
  description = "Public URL of the Worker"
  value       = "https://${cloudflare_workers_script.farm.script_name}.${var.workers_subdomain}.workers.dev"
}
