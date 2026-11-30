output "script_name" {
  description = "Deployed Worker name"
  value       = cloudflare_workers_script.farm.script_name
}

output "url" {
  description = "Public URL of the Worker"
  value       = "https://${cloudflare_workers_script.farm.script_name}.${var.workers_subdomain}.workers.dev"
}

output "kv_namespace_id" {
  description = "ID of the state namespace, null when KV is off"
  value       = var.kv_binding == null ? null : cloudflare_workers_kv_namespace.state[0].id
}
