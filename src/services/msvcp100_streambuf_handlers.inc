if(service.family=="msvcp140.dll" && msvcp_detail::c_export(symbol))return invoke_msvcp100(state,memory,service);
if((service.family=="msvcp110.dll" || service.family=="msvcp120.dll") && symbol.ends_with("_shared_ptr_spin_lock"))return invoke_msvcp100(state,memory,service);
if(msvcp_detail::stream_version(service.family) && msvcp_streambuf::binding(symbol))return invoke_msvcp100(state,memory,service);
if(msvcp_streambuf::member_binding(msvcp_detail::stream_version(service.family),symbol))return invoke_msvcp100(state,memory,service);
if(service.family==msvcp_streambuf::delete_family)return invoke_msvcp100(state,memory,service);
