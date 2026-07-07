from fastapi import FastAPI, HTTPException
from pydantic import BaseModel
import subprocess
import json
import os

app = FastAPI(title="Clang Parser API", version="1.0")

class CFGRequest(BaseModel):
    file_path: str
    func_name: str

@app.post("/api/cfg")
def get_cfg(request: CFGRequest):
    # 1. Kiểm tra sự tồn tại của file nguồn
    if not os.path.exists(request.file_path):
        raise HTTPException(status_code=404, detail=f"Source file not found: {request.file_path}")

    # 2. Tìm thư mục chứa compile_commands.json bằng cách đi ngược lên thư mục cha
    project_dir = os.path.dirname(request.file_path)
    compile_commands_dir = None

    curr = project_dir
    while curr and curr != '/':
        if os.path.exists(os.path.join(curr, "compile_commands.json")):
            compile_commands_dir = curr
            break
        if os.path.exists(os.path.join(curr, "build", "compile_commands.json")):
            compile_commands_dir = os.path.join(curr, "build")
            break
        parent = os.path.dirname(curr)
        if parent == curr:
            break
        curr = parent

    # 3. Xây dựng câu lệnh gọi clang_parser
    cmd = ["/app/clang_parser"]
    if compile_commands_dir:
        cmd.extend(["-p", compile_commands_dir])
    
    cmd.extend(["-cache-dir", "/output/ast"])
    cmd.extend([f"-func={request.func_name}"])
    cmd.extend([request.file_path])

    # Nếu không có database, bổ sung include flags mặc định
    if not compile_commands_dir:
        cmd.extend(["--", "-x", "c++", "-std=c++17", f"-I{project_dir}"])

    try:
        # Cấu hình biến môi trường thư viện liên kết động
        env = os.environ.copy()
        env["LD_LIBRARY_PATH"] = "/app/libs"

        # Thực thi tiến trình con để xử lý AST cache & dựng CFG
        result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)

        if result.returncode != 0 and not result.stdout:
            raise HTTPException(status_code=500, detail=f"Clang Parser failed: {result.stderr}")

        # 4. Trả về đồ thị CFG đã dựng
        # Ưu tiên đọc file chuyên biệt trong output/cfg trước
        cfg_file_path = f"/output/cfg/{request.func_name}.json"
        if os.path.exists(cfg_file_path):
            with open(cfg_file_path, "r") as f:
                cfg_data = json.load(f)
            return cfg_data

        # Fallback: Parse từ stdout của parser
        if result.stdout:
            try:
                parsed_stdout = json.loads(result.stdout)
                results = parsed_stdout
                if isinstance(parsed_stdout, dict) and "results" in parsed_stdout:
                    results = parsed_stdout["results"]
                for item in results:
                    for func in item.get("functions", []):
                        if func.get("name") == request.func_name and "cfg" in func:
                            return func["cfg"]
            except Exception as e:
                raise HTTPException(status_code=500, detail=f"Error parsing parser stdout JSON: {str(e)}")

        raise HTTPException(status_code=404, detail=f"CFG not found for function: {request.func_name}")

    except HTTPException:
        raise
    except Exception as e:
        raise HTTPException(status_code=500, detail=f"Internal Server Error: {str(e)}")
