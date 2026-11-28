using StringMemory=MsvcpStringMemory;
StringMemory storage_memory{*this,memory,state,p,e,npos};
const msvcp_string_storage::String<true,StringMemory> cow{storage_memory,self};
